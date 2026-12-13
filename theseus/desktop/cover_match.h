// cover_match.h: finds a game's box art in a list of No-Intro / Redump style
// names ("Tom Clancy's Splinter Cell - Pandora Tomorrow (USA)"). Disc images
// and XBE titles rarely match those letter for letter: words are missing,
// joined ("Megaman") or misspelt, and sequels say 2 for II.
//
// Better no cover than the wrong one, so a sequel number has to agree and
// nearly every word asked for has to be there.
#pragma once

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>

namespace covermatch {

inline bool IsNumber(const std::string& w)
{
	return !w.empty() && w.find_first_not_of("0123456789") == std::string::npos;
}

// Lower case words, without tags in brackets, filler words and apostrophes.
inline std::vector<std::string> Words(const std::string& name)
{
	static const struct { const char* from; const char* to; } kSame[] = {
		{ "ii", "2" }, { "iii", "3" }, { "iv", "4" }, { "vi", "6" }, { "vii", "7" }, { "viii", "8" },
		{ "gta", "grand theft auto" }, { "se", "special edition" }, { "goty", "game year" },
		{ "kotor", "knights old republic" },
	};
	static const char* kFiller[] = { "the", "a", "an", "of", "and", "to", "edition" };

	std::vector<std::string> out;
	std::string w;
	auto flush = [&]() {
		if (w.empty()) return;
		std::string s = w;
		w.clear();
		for (const auto& k : kSame)
			if (s == k.from) { s = k.to; break; }
		size_t at = 0;
		while (at <= s.size()) {
			size_t sp = s.find(' ', at);
			std::string one = s.substr(at, sp == std::string::npos ? std::string::npos : sp - at);
			bool filler = false;
			for (const char* f : kFiller) filler |= one == f;
			if (!filler && !one.empty()) out.push_back(one);
			if (sp == std::string::npos) break;
			at = sp + 1;
		}
	};
	for (size_t i = 0; i < name.size(); i++) {
		unsigned char c = (unsigned char)name[i];
		if (c == '(' || c == '[') {
			// "(USA)" goes; "(2)", a list's own duplicate mark, stays a number.
			size_t e = name.find(c == '(' ? ')' : ']', i);
			if (e == std::string::npos) break;
			flush();
			std::string in = name.substr(i + 1, e - i - 1);
			if (IsNumber(in) && in.size() == 1) out.push_back(in);
			i = e;
		} else if (c == '\'' || c == '`') {
			continue;
		} else if (isalnum(c) || c >= 0x80) {
			w.push_back((char)tolower(c));
		} else {
			flush();
		}
	}
	flush();
	return out;
}

// One or two letters off, for words long enough that it's a typo.
inline bool SameWord(const std::string& a, const std::string& b)
{
	if (a == b) return true;
	if (a.size() < 5 || b.size() < 5 || IsNumber(a) || IsNumber(b)) return false;
	size_t la = a.size(), lb = b.size();
	if ((la > lb ? la - lb : lb - la) > 1) return false;
	std::vector<int> prev(lb + 1), cur(lb + 1);
	for (size_t j = 0; j <= lb; j++) prev[j] = (int)j;
	for (size_t i = 1; i <= la; i++) {
		cur[0] = (int)i;
		for (size_t j = 1; j <= lb; j++)
			cur[j] = std::min(std::min(prev[j] + 1, cur[j - 1] + 1), prev[j - 1] + (a[i - 1] != b[j - 1]));
		prev.swap(cur);
	}
	return prev[lb] <= (std::min(la, lb) >= 8 ? 2 : 1);
}

// 0 for no match, up to 1 for the same words.
inline float Score(const std::vector<std::string>& want, const std::vector<std::string>& have)
{
	if (want.empty() || have.empty()) return 0.0f;
	std::vector<bool> used(have.size(), false);
	int found = 0;
	for (size_t i = 0; i < want.size(); i++) {
		bool hit = false;
		for (size_t j = 0; j < have.size() && !hit; j++)
			if (!used[j] && SameWord(want[i], have[j])) { used[j] = hit = true; }
		// "megaman" for "mega man", and the other way round.
		for (size_t j = 0; j + 1 < have.size() && !hit; j++)
			if (!used[j] && !used[j + 1] && want[i] == have[j] + have[j + 1])
				used[j] = used[j + 1] = hit = true;
		if (!hit && i + 1 < want.size())
			for (size_t j = 0; j < have.size() && !hit; j++)
				if (!used[j] && want[i] + want[i + 1] == have[j]) { used[j] = hit = true; found++; i++; }
		if (hit) found++;
		else if (IsNumber(want[i])) return 0.0f;
	}
	int words = 0, extra = 0, extraNumbers = 0;
	for (size_t j = 0; j < have.size(); j++) {
		words++;
		if (used[j]) continue;
		extra++;
		extraNumbers += IsNumber(have[j]);
	}
	float asked = (float)found / (float)want.size();
	if (asked < 0.75f || (float)(words - extra) / (float)words < 0.3f) return 0.0f;
	float s = asked - 0.04f * extra - 0.15f * extraNumbers;
	return s > 0.0f ? s : 0.0f;
}

// Same game, several prints: the American box, then whatever's left.
inline float RegionBonus(const std::string& name)
{
	if (name.find("(Demo") != std::string::npos || name.find("(Beta") != std::string::npos
	    || name.find("(Proto") != std::string::npos) return -0.2f;
	float special = name.find('[') != std::string::npos ? -0.005f : 0.0f;
	if (name.find("USA") != std::string::npos) return 0.015f + special;
	if (name.find("World") != std::string::npos) return 0.012f + special;
	if (name.find("Europe") != std::string::npos) return 0.008f + special;
	return -0.1f;
}

// The best of list for this name, or -1.
inline int Best(const std::string& name, const std::vector<std::string>& list)
{
	const std::vector<std::string> want = Words(name);
	int best = -1;
	float top = 0.5f;
	for (size_t i = 0; i < list.size(); i++) {
		float s = Score(want, Words(list[i]));
		if (s <= 0.0f) continue;
		s += RegionBonus(list[i]);
		if (s > top) { top = s; best = (int)i; }
	}
	return best;
}

} // namespace covermatch
