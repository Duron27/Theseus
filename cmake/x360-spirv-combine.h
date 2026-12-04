// x360-spirv-combine.h: folds bgfx's separate texture + sampler pairs into
// combined image samplers, for vulkan4xenon (the Xbox 360), whose descriptor
// sets hold uniform buffers and combined image samplers only.
//
// bgfx's shaderc declares each SAMPLER2D(s_x, n) as two UniformConstant
// variables: s_xTexture (OpTypeImage, binding n + 2) and s_xSampler
// (OpTypeSampler, binding n + 18), loads both and joins them with
// OpSampledImage at each sample. Rewritten:
//   - the texture variable becomes a pointer to OpTypeSampledImage(image),
//     keeping its binding, and its loads give the sampled image;
//   - each OpSampledImage(load tex, load smp) goes, its result replaced by
//     the texture load;
//   - the sampler variable, its loads, names, decorations and entry point
//     interface mentions go.
// The type and pointer the variable needs are put right after its
// OpTypeImage (an OpTypeSampledImage of that image declared later moves up),
// so every declaration still precedes its use.
//
// Words are in the host's order. Returns false (and leaves out alone) if
// the module is not of that shape: a texture used other than by
// OpSampledImage, or a sampler with no texture.
#pragma once

#include <stdint.h>
#include <string.h>
#include <map>
#include <set>
#include <vector>

namespace x360spv {

enum : uint32_t {
	OpName = 5, OpMemberName = 6, OpEntryPoint = 15,
	OpTypeImage = 25, OpTypeSampler = 26, OpTypeSampledImage = 27, OpTypePointer = 32,
	OpVariable = 59, OpLoad = 61, OpDecorate = 71, OpSampledImage = 86,
	StorageUniformConstant = 0, DecorationBinding = 33,
};

struct Insn { uint32_t op; std::vector<uint32_t> w; }; // w = whole instruction, w[0] included

inline bool combineSamplers(const uint32_t* in, uint32_t count, std::vector<uint32_t>& out)
{
	if (count < 5 || in[0] != 0x07230203)
		return false;

	std::vector<Insn> insns;
	for (uint32_t i = 5; i < count; ) {
		const uint32_t n = in[i] >> 16;
		if (n == 0 || i + n > count)
			return false;
		insns.push_back(Insn{ in[i] & 0xffff, std::vector<uint32_t>(in + i, in + i + n) });
		i += n;
	}
	uint32_t bound = in[3];

	std::set<uint32_t> imageTypes, samplerTypes;
	std::map<uint32_t, uint32_t> ptrPointee;          // UniformConstant pointer -> pointee
	std::map<uint32_t, uint32_t> sampledOfImage;      // image type -> OpTypeSampledImage id
	std::map<uint32_t, uint32_t> varPtr;              // UniformConstant variable -> pointer type
	std::map<uint32_t, uint32_t> binding;
	for (const Insn& in_ : insns) {
		const std::vector<uint32_t>& w = in_.w;
		switch (in_.op) {
		case OpTypeImage:        imageTypes.insert(w[1]); break;
		case OpTypeSampler:      samplerTypes.insert(w[1]); break;
		case OpTypeSampledImage: sampledOfImage[w[2]] = w[1]; break;
		case OpTypePointer:      if (w[2] == StorageUniformConstant) ptrPointee[w[1]] = w[3]; break;
		case OpVariable:         if (w[3] == StorageUniformConstant) varPtr[w[2]] = w[1]; break;
		case OpDecorate:         if (w[2] == DecorationBinding) binding[w[1]] = w[3]; break;
		default: break;
		}
	}

	std::set<uint32_t> texVars, smpVars;
	for (auto& v : varPtr) {
		auto p = ptrPointee.find(v.second);
		if (p == ptrPointee.end()) continue;
		if (imageTypes.count(p->second))   texVars.insert(v.first);
		if (samplerTypes.count(p->second)) smpVars.insert(v.first);
	}
	if (smpVars.empty())
		return false; // nothing to do

	// Loads of either kind, and what OpSampledImage joins.
	std::map<uint32_t, uint32_t> loadOf;   // load result -> variable
	for (const Insn& i : insns)
		if (i.op == OpLoad && (texVars.count(i.w[3]) || smpVars.count(i.w[3])))
			loadOf[i.w[2]] = i.w[3];
	std::map<uint32_t, uint32_t> replace;  // OpSampledImage result -> texture load
	std::set<uint32_t> usedTexVars;
	for (const Insn& i : insns) {
		if (i.op != OpSampledImage) continue;
		auto t = loadOf.find(i.w[3]), s = loadOf.find(i.w[4]);
		if (t == loadOf.end() || s == loadOf.end() || !texVars.count(t->second) || !smpVars.count(s->second))
			return false;
		replace[i.w[2]] = i.w[3];
		usedTexVars.insert(t->second);
	}
	// A texture load must feed OpSampledImage only (no OpImageFetch/size
	// queries on the bare image); a sampler, likewise.
	// Checked where an image or sampler value can go: the image operand of
	// the image instructions, and the id operands of OpStore, OpCopyObject,
	// OpSelect, OpPhi and OpFunctionCall (other words may be literals).
	for (const Insn& i : insns) {
		size_t from = 0;
		switch (i.op) {
		case 62:  from = 2; break;  // OpStore pointer object
		case 83:  from = 3; break;  // OpCopyObject
		case 169: from = 3; break;  // OpSelect
		case 245: from = 3; break;  // OpPhi (value, parent) pairs
		case 57:  from = 4; break;  // OpFunctionCall arguments
		default:
			if (i.op >= 87 && i.op <= 107 && i.w.size() > 3 && loadOf.count(i.w[3]))
				return false;
			continue;
		}
		for (size_t k = from; k < i.w.size(); ++k)
			if (loadOf.count(i.w[k]))
				return false;
	}

	// Each used texture's image type gets a sampled image type and a
	// UniformConstant pointer to it.
	std::map<uint32_t, uint32_t> newPtrOfImage;   // image type -> pointer to its sampled image
	std::map<uint32_t, uint32_t> sampledFor;      // image type -> sampled image type
	for (uint32_t v : usedTexVars) {
		const uint32_t img = ptrPointee[varPtr[v]];
		if (!sampledFor.count(img)) {
			auto s = sampledOfImage.find(img);
			sampledFor[img] = s != sampledOfImage.end() ? s->second : bound++;
			newPtrOfImage[img] = bound++;
		}
	}

	std::vector<Insn> res;
	res.reserve(insns.size() + 4);
	for (Insn i : insns) {
		switch (i.op) {
		case OpName:
		case OpDecorate:
			if (smpVars.count(i.w[1])) continue;
			break;
		case OpEntryPoint: {
			// Interface ids follow the literal name string.
			size_t k = 3;
			while (k < i.w.size()) { const uint32_t word = i.w[k++]; if ((word >> 24) == 0 || (word & 0xff) == 0 || ((word >> 8) & 0xff) == 0 || ((word >> 16) & 0xff) == 0) break; }
			std::vector<uint32_t> w(i.w.begin(), i.w.begin() + k);
			for (; k < i.w.size(); ++k) if (!smpVars.count(i.w[k])) w.push_back(i.w[k]);
			w[0] = (uint32_t(w.size()) << 16) | OpEntryPoint;
			i.w = w;
			break; }
		case OpTypeSampledImage:
			if (sampledFor.count(i.w[2])) continue; // re-emitted after its image
			break;
		case OpVariable:
			if (smpVars.count(i.w[2])) continue;
			if (usedTexVars.count(i.w[2])) i.w[1] = newPtrOfImage[ptrPointee[varPtr[i.w[2]]]];
			break;
		case OpLoad:
			if (loadOf.count(i.w[2])) {
				const uint32_t v = loadOf[i.w[2]];
				if (smpVars.count(v)) continue;
				if (usedTexVars.count(v)) i.w[1] = sampledFor[ptrPointee[varPtr[v]]];
			}
			break;
		case OpSampledImage:
			if (replace.count(i.w[2])) continue;
			break;
		default:
			// A sampled image is read as operand 3 of the sample, fetch,
			// gather, OpImage and query instructions (OpImageSample* 87..96,
			// OpImageFetch 95, gathers 96/97, OpImage 100, queries 101..107).
			if (i.op >= 87 && i.op <= 107 && i.w.size() > 3) {
				auto r = replace.find(i.w[3]);
				if (r != replace.end()) i.w[3] = r->second;
			}
			break;
		}
		res.push_back(i);
		if (i.op == OpTypeImage && sampledFor.count(i.w[1])) {
			const uint32_t img = i.w[1];
			res.push_back(Insn{ OpTypeSampledImage, { (3u << 16) | OpTypeSampledImage, sampledFor[img], img } });
			res.push_back(Insn{ OpTypePointer, { (4u << 16) | OpTypePointer, newPtrOfImage[img], StorageUniformConstant, sampledFor[img] } });
		}
	}

	out.assign(in, in + 5);
	out[3] = bound;
	for (const Insn& i : res) out.insert(out.end(), i.w.begin(), i.w.end());
	return true;
}

} // namespace x360spv
