// cover_flow.cpp: CCoverFlow, the box art view of a title list. The scene
// keeps the cursor and does the launching; this draws the covers around it.
//
// It lays itself out in front of the camera instead of in the room: one unit
// is the height of the screen, the origin its middle, at whatever field of
// view is bound. Its children (the title under the covers) share that space,
// so a scene can place Text with plain numbers.
//
// Colors come from the skin's own materials. Pictures are decoded on a worker
// thread and only the ones near the cursor are kept.

#include "std.h"
#include "dashapp.h"
#include "theseus.h"
#include "node.h"
#include "runner.h"
#include "games_rows.h"
#include "game_art.h"
#include "virtual_games.h"
#include "xcloud_client.h"
#include "stb_image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

extern D3DXMATRIX g_cameraWorld;
extern D3DXMATRIX g_matProjection;
extern float g_nEffectAlpha;

class CMatInfo;
CMatInfo* LookupMatInfo(const TCHAR* szName);
DWORD MatInfo_GetColor(CMatInfo* p, int idx);

// ---- Pictures ---------------------------------------------------------------

namespace {

struct Pixels {
	std::string path;
	unsigned char* rgba;   // NULL when it wouldn't decode
	int w, h;
};

// Never freed: the worker may still be decoding while the process exits.
struct Loader {
	std::mutex mtx;
	std::condition_variable wake;
	std::deque<std::pair<std::string, int> > wanted;   // path, tallest useful height
	std::deque<Pixels> ready;
	bool running;
};

Loader& TheLoader()
{
	static Loader* s = new Loader();
	return *s;
}

// Averages down to dh rows. The textures have no mipmaps, so a print sized
// scan drawn as is would sparkle while it moves.
unsigned char* ShrinkTo(unsigned char* src, int& w, int& h, int dh)
{
	if (h <= dh) return src;
	int dw = w * dh / h;
	if (dw < 1) dw = 1;
	unsigned char* dst = (unsigned char*)malloc((size_t)dw * dh * 4);
	if (!dst) return src;
	for (int y = 0; y < dh; y++) {
		int y0 = (int)((long long)y * h / dh), y1 = (int)((long long)(y + 1) * h / dh);
		if (y1 <= y0) y1 = y0 + 1;
		for (int x = 0; x < dw; x++) {
			int x0 = (int)((long long)x * w / dw), x1 = (int)((long long)(x + 1) * w / dw);
			if (x1 <= x0) x1 = x0 + 1;
			unsigned sum[4] = { 0, 0, 0, 0 }, n = 0;
			for (int sy = y0; sy < y1; sy++) {
				const unsigned char* p = src + ((size_t)sy * w + x0) * 4;
				for (int sx = x0; sx < x1; sx++, p += 4, n++)
					for (int c = 0; c < 4; c++) sum[c] += p[c];
			}
			unsigned char* o = dst + ((size_t)y * dw + x) * 4;
			for (int c = 0; c < 4; c++) o[c] = (unsigned char)(sum[c] / n);
		}
	}
	free(src);
	w = dw;
	h = dh;
	return dst;
}

void LoaderThread()
{
	Loader& l = TheLoader();
	for (;;) {
		std::pair<std::string, int> job;
		{
			std::unique_lock<std::mutex> lk(l.mtx);
			while (l.wanted.empty()) l.wake.wait(lk);
			job = l.wanted.front();
			l.wanted.pop_front();
		}
		Pixels p;
		p.path = job.first;
		p.w = p.h = 0;
		int ch = 0;
		p.rgba = stbi_load(job.first.c_str(), &p.w, &p.h, &ch, 4);
		if (p.rgba) p.rgba = ShrinkTo(p.rgba, p.w, p.h, job.second);
		std::lock_guard<std::mutex> lk(l.mtx);
		l.ready.push_back(p);
	}
}

struct Vert {
	float x, y, z;
	DWORD color;
	float u, v;
};
const DWORD kVertFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;

DWORD Argb(float a, DWORD rgb, float bright)
{
	int c[3] = { (int)((rgb >> 16) & 255), (int)((rgb >> 8) & 255), (int)(rgb & 255) };
	for (int i = 0; i < 3; i++) {
		c[i] = (int)(c[i] * bright);
		if (c[i] > 255) c[i] = 255;
	}
	a *= g_nEffectAlpha;
	if (a < 0.0f) a = 0.0f;
	if (a > 1.0f) a = 1.0f;
	return ((DWORD)(int)(a * 255.0f) << 24) | ((DWORD)c[0] << 16) | ((DWORD)c[1] << 8) | (DWORD)c[2];
}

DWORD SkinColor(const TCHAR* szMaterial, int idx, DWORD fallback)
{
	CMatInfo* p = LookupMatInfo(szMaterial);
	DWORD c = p ? (MatInfo_GetColor(p, idx) & 0xffffff) : 0;
	return c ? c : fallback;
}

} // namespace

// ---- The node -----------------------------------------------------------------

class CCoverFlow : public CGroup
{
	DECLARE_NODE(CCoverFlow, CGroup)
	DECLARE_NODE_PROPS()
	DECLARE_NODE_FUNCTIONS()
public:
	CCoverFlow();
	~CCoverFlow();

	void Render();
	void Advance(float dt);

	// Script: show or hide (it fades), and where the list's cursor is.
	void Show(int on);
	void SetCursor(int row);
	// The next row whose name starts with another letter, dir 1 or -1.
	int NextLetter(int row, int dir);

	CNode* m_source;    // the GamesCollection whose rows these are

private:
	struct Picture {
		IDirect3DTexture8* tex;
		float aspect;       // width over height
		unsigned used;      // frame it was last wanted
		bool failed;
	};
	struct Cover {          // one row, placed for this frame
		D3DXVECTOR3 at;     // bottom middle, on the floor
		float cosTurn, sinTurn;
		float w, h, bright, alpha, side;
		Picture* art;
		bool isBox;         // box art, as opposed to an icon on a blank case
	};

	struct Art {            // where a title's picture is, asked again now and then
		std::string path;
		bool isBox;
		XTIME until;
	};

	const Art& FindArt(int game);
	Picture* Wanted(const std::string& path);
	void Collect();
	void DropPictures(size_t keep);

	void Place(float offset, Cover& c);
	void DrawCover(const Cover& c, bool mirrored);
	void Quad(const Cover& c, const D3DXVECTOR3 p[4], const float uv[4], IDirect3DTexture8* tex, DWORD top, DWORD bottom);
	void MakeGlow();

	std::map<std::string, Picture> m_pictures;
	std::map<std::string, Art> m_art;   // by title ID
	IDirect3DTexture8* m_glow;
	int m_cursor;
	float m_pos;            // the row in front, on its way to m_cursor
	float m_show;           // 0 hidden, 1 there
	bool m_wantShow;
	unsigned m_frame;
	DWORD m_caseColor, m_edgeColor;
};

IMPLEMENT_NODE("CoverFlow", CCoverFlow, CGroup)

START_NODE_PROPS(CCoverFlow, CGroup)
	NODE_PROP(pt_node, CCoverFlow, source)
END_NODE_PROPS()

#undef _FND_CLASS
#define _FND_CLASS CCoverFlow
START_NODE_FUN(CCoverFlow, CGroup)
	NODE_FUN_VI(Show)
	NODE_FUN_VI(SetCursor)
	NODE_FUN_III(NextLetter)
END_NODE_FUN()

static const int   SIDE_COVERS   = 6;       // drawn each side of the middle one
static const int   LOAD_AHEAD    = 9;       // and kept loaded
static const size_t MAX_PICTURES = 40;
static const float COVER_H       = 0.56f;   // of the screen's height
static const float COVER_MAX_W   = 0.60f;
static const float FLOOR_Y       = -0.205f;
static const float SIDE_ANGLE    = 1.08f;   // radians
static const float SIDE_GAP      = 0.46f;   // middle to the first one beside it
static const float SIDE_STEP     = 0.155f;  // and between the rest
static const float SIDE_BACK     = 0.22f;
static const float CASE_DEPTH    = 0.026f;
static const float CASE_ASPECT   = 0.71f;   // an Xbox case
static const float MIRROR_H      = 0.36f;   // how much of the reflection shows
static const float FADE_TIME     = 0.28f;

CCoverFlow::CCoverFlow()
{
	m_source = NULL;
	m_glow = NULL;
	m_cursor = 0;
	m_pos = 0.0f;
	m_show = 0.0f;
	m_wantShow = false;
	m_frame = 0;
	m_caseColor = m_edgeColor = 0;
}

CCoverFlow::~CCoverFlow()
{
	DropPictures(0);
	if (m_glow) m_glow->Release();
	if (m_source) m_source->Release();
}

void CCoverFlow::Show(int on)
{
	if (on && m_show <= 0.0f) m_pos = (float)m_cursor;
	m_wantShow = on != 0;
}

void CCoverFlow::SetCursor(int row)
{
	m_cursor = row < 0 ? 0 : row;
	// A long jump shows the last few covers going by, not all of them.
	float most = (float)SIDE_COVERS + 2.0f;
	if (m_pos < m_cursor - most) m_pos = m_cursor - most;
	if (m_pos > m_cursor + most) m_pos = m_cursor + most;
	if (m_show <= 0.0f) m_pos = (float)m_cursor;
}

static int FirstLetter(const char* name)
{
	int c = toupper((unsigned char)name[0]);
	return (c >= '0' && c <= '9') ? '0' : c;
}

int CCoverFlow::NextLetter(int row, int dir)
{
	int n = GamesRows_Count(m_source);
	GamesRow r;
	if (n <= 0 || !GamesRows_Get(m_source, row, &r)) return 0;
	int letter = FirstLetter(r.name), at = row;
	if (dir > 0) {
		while (++at < n && GamesRows_Get(m_source, at, &r) && FirstLetter(r.name) == letter) {}
		return at < n ? at : n - 1;
	}
	// Back to the start of this letter first, then to the start of the one before.
	if (at > 0 && GamesRows_Get(m_source, at - 1, &r)) {
		letter = FirstLetter(r.name);
		at--;
		while (at > 0 && GamesRows_Get(m_source, at - 1, &r) && FirstLetter(r.name) == letter) at--;
	}
	return at;
}

void CCoverFlow::Advance(float dt)
{
	CGroup::Advance(dt);
	if (m_wantShow) m_show = m_show + dt / FADE_TIME;
	else            m_show = m_show - dt / FADE_TIME;
	if (m_show > 1.0f) m_show = 1.0f;
	if (m_show < 0.0f) {
		m_show = 0.0f;
		if (!m_pictures.empty()) DropPictures(0);
		m_art.clear();
	}

	float left = (float)m_cursor - m_pos;
	float step = 1.0f - expf(-dt * 11.0f);
	m_pos += left * step;
	if (fabsf((float)m_cursor - m_pos) < 0.002f) m_pos = (float)m_cursor;
}

// ---- Pictures ----

// The answer is kept for a couple of seconds: it costs file lookups, and art
// that's still downloading should turn up without leaving the list.
const CCoverFlow::Art& CCoverFlow::FindArt(int game)
{
	const VirtualGame& g = g_vgames.games[game];
	std::string key = g.titleID[0] ? g.titleID : g.name;
	std::map<std::string, Art>::iterator it = m_art.find(key);
	if (it != m_art.end() && TheseusGetNow() < it->second.until) return it->second;

	Art a;
	a.isBox = true;
	a.until = TheseusGetNow() + 2.0;
	if (VGames_IsStreaming(g)) {
		a.path = Xcloud_ArtCachePath(g.titleID);
	} else if (const char* cover = GameArt_CachedPath(g.titleID, "cover")) {
		a.path = cover;
	} else {
		const char* icon = VGames_GetIconPath(game);
		a.path = icon ? icon : "";
		a.isBox = false;
	}
	return m_art[key] = a;
}

CCoverFlow::Picture* CCoverFlow::Wanted(const std::string& path)
{
	std::map<std::string, Picture>::iterator it = m_pictures.find(path);
	if (it == m_pictures.end()) {
		Picture p = { NULL, 1.0f, m_frame, false };
		it = m_pictures.insert(std::make_pair(path, p)).first;
		int tallest = (int)(TheseusGetViewHeight() * COVER_H * 1.15f);
		Loader& l = TheLoader();
		std::lock_guard<std::mutex> lk(l.mtx);
		l.wanted.push_back(std::make_pair(path, tallest < 256 ? 256 : tallest));
		if (!l.running) {
			l.running = true;
			std::thread(LoaderThread).detach();
		}
		l.wake.notify_one();
	}
	it->second.used = m_frame;
	return &it->second;
}

// Takes one decoded picture a frame; the upload is the part that could stutter.
void CCoverFlow::Collect()
{
	Pixels p;
	{
		Loader& l = TheLoader();
		std::lock_guard<std::mutex> lk(l.mtx);
		if (l.ready.empty()) return;
		p = l.ready.front();
		l.ready.pop_front();
	}
	std::map<std::string, Picture>::iterator it = m_pictures.find(p.path);
	if (it != m_pictures.end() && !it->second.tex) {
		it->second.failed = true;
		if (p.rgba && p.w > 0 && p.h > 0) {
			IDirect3DTexture8* tex = new IDirect3DTexture8();
			if (tex->CreateFromRGBA((UINT)p.w, (UINT)p.h, p.rgba)) {
				it->second.tex = tex;
				it->second.aspect = (float)p.w / (float)p.h;
				it->second.failed = false;
			} else {
				tex->Release();
			}
		}
	}
	free(p.rgba);
}

// Lets the longest unused go until keep are left. Ones not asked for this
// frame only, unless everything goes.
void CCoverFlow::DropPictures(size_t keep)
{
	while (m_pictures.size() > keep) {
		std::map<std::string, Picture>::iterator old = m_pictures.begin();
		for (std::map<std::string, Picture>::iterator it = m_pictures.begin(); it != m_pictures.end(); ++it)
			if (it->second.used < old->second.used) old = it;
		if (keep && old->second.used == m_frame) return;
		if (old->second.tex) old->second.tex->Release();
		m_pictures.erase(old);
	}
	if (!keep) {
		Loader& l = TheLoader();
		std::lock_guard<std::mutex> lk(l.mtx);
		l.wanted.clear();
	}
}

void CCoverFlow::MakeGlow()
{
	const int N = 64;
	static BYTE px[N * N * 4];
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) {
			float dx = (x + 0.5f) / N * 2.0f - 1.0f, dy = (y + 0.5f) / N * 2.0f - 1.0f;
			float a = 1.0f - sqrtf(dx * dx + dy * dy);
			if (a < 0.0f) a = 0.0f;
			BYTE* p = px + (y * N + x) * 4;
			p[0] = p[1] = p[2] = 255;
			p[3] = (BYTE)(a * a * 255.0f);
		}
	m_glow = new IDirect3DTexture8();
	if (!m_glow->CreateFromRGBA(N, N, px)) { m_glow->Release(); m_glow = NULL; }
}

// ---- Drawing ----

// offset is how many rows from the middle, fractions while sliding.
void CCoverFlow::Place(float offset, Cover& c)
{
	float near_ = offset < -1.0f ? -1.0f : offset > 1.0f ? 1.0f : offset;
	float far_ = offset - near_;
	float t = fabsf(near_);
	float s = t * t * (3.0f - 2.0f * t);

	float turn = (near_ < 0.0f ? 1.0f : -1.0f) * s * SIDE_ANGLE;
	c.cosTurn = cosf(turn);
	c.sinTurn = sinf(turn);
	c.at = D3DXVECTOR3(near_ * SIDE_GAP + far_ * SIDE_STEP, FLOOR_Y, -s * SIDE_BACK - fabsf(far_) * 0.02f);

	c.side = near_;
	c.bright = 1.0f - 0.38f * s - 0.05f * fabsf(far_);
	c.alpha = (float)SIDE_COVERS + 0.5f - fabsf(offset);
	if (c.alpha > 1.0f) c.alpha = 1.0f;
}

// p goes top left, top right, bottom left, bottom right; uv is u0 v0 u1 v1.
void CCoverFlow::Quad(const Cover& c, const D3DXVECTOR3 p[4], const float uv[4], IDirect3DTexture8* tex, DWORD top, DWORD bottom)
{
	Vert v[4];
	for (int i = 0; i < 4; i++) {
		v[i].x = c.at.x + p[i].x * c.cosTurn + p[i].z * c.sinTurn;
		v[i].y = c.at.y + p[i].y;
		v[i].z = c.at.z - p[i].x * c.sinTurn + p[i].z * c.cosTurn;
		v[i].color = i < 2 ? top : bottom;
		v[i].u = uv[(i & 1) ? 2 : 0];
		v[i].v = uv[(i & 2) ? 3 : 1];
	}
	TheseusSetTexture(0, tex);
	DWORD op = tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2;
	TheseusSetTextureStageState(0, D3DTSS_COLOROP, op);
	TheseusSetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	TheseusSetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	TheseusSetTextureStageState(0, D3DTSS_ALPHAOP, op);
	TheseusSetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	TheseusSetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	TheseusSetVertexShader(kVertFVF);
	TheseusGetD3DDev()->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vert));
}

// The reflection is the same box upside down under the floor, cut off at
// MIRROR_H and fading toward the cut.
void CCoverFlow::DrawCover(const Cover& c, bool mirrored)
{
	const float all[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	const float dir = mirrored ? -1.0f : 1.0f;
	const float gap = mirrored ? 0.006f : 0.0f;

	// Height above the floor to a corner, and the alpha that far up.
	struct Face {
		static void Make(D3DXVECTOR3 p[4], float x0, float z0, float x1, float z1, float y0, float y1)
		{
			p[0] = D3DXVECTOR3(x0, y1, z0);
			p[1] = D3DXVECTOR3(x1, y1, z1);
			p[2] = D3DXVECTOR3(x0, y0, z0);
			p[3] = D3DXVECTOR3(x1, y0, z1);
		}
	};
	// shade darkens toward the bottom, for the blank case.
	auto draw = [&](float x0, float z0, float x1, float z1, float y0, float y1, IDirect3DTexture8* tex, DWORD rgb, float bright, float alpha, float shade = 1.0f) {
		float uv[4] = { all[0], all[1], all[2], all[3] };
		float topA = alpha, botA = alpha;
		if (mirrored) {
			if (y0 >= MIRROR_H * c.h) return;
			if (y1 > MIRROR_H * c.h) {
				uv[1] = 1.0f - (MIRROR_H * c.h - y0) / (y1 - y0);
				y1 = MIRROR_H * c.h;
			}
			topA = alpha * 0.42f * (1.0f - y1 / (MIRROR_H * c.h));
			botA = alpha * 0.42f * (1.0f - y0 / (MIRROR_H * c.h));
		}
		D3DXVECTOR3 p[4];
		Face::Make(p, x0, z0, x1, z1, dir * y0 - gap, dir * y1 - gap);
		Quad(c, p, uv, tex, Argb(topA, rgb, bright), Argb(botA, rgb, bright * shade));
	};

	const float hw = c.w * 0.5f, z = 0.0f;
	const float rim = 0.0045f;
	const float focus = 1.0f - fabsf(c.side);   // 1 for the one in front

	// The edge turned our way: the outer one, since the sides face inward.
	if (c.side != 0.0f) {
		float x = c.side < 0.0f ? -hw : hw;
		draw(x, -CASE_DEPTH, x, z, 0.0f, c.h, NULL, m_caseColor, 0.75f * c.bright, c.alpha);
	}

	// A thin rim in the menu's color, lit up on the one in front.
	draw(-hw - rim, z, hw + rim, z, -rim, c.h + rim, NULL, m_edgeColor, (0.35f + 0.65f * focus) * c.bright, c.alpha);

	IDirect3DTexture8* tex = c.art ? c.art->tex : NULL;
	if (c.isBox && tex) {
		draw(-hw, z, hw, z, 0.0f, c.h, tex, 0xffffff, c.bright, c.alpha);
		return;
	}

	// No box art: a plain case with the game's icon on it.
	draw(-hw, z, hw, z, 0.0f, c.h, NULL, m_caseColor, 0.50f * c.bright, c.alpha, 0.25f);
	draw(-hw, z, hw, z, c.h * 0.885f, c.h, NULL, m_edgeColor, 0.50f * c.bright, c.alpha, 0.45f);
	if (tex) {
		float iw = c.w * 0.70f, ih = iw / c.art->aspect;
		if (ih > c.h * 0.7f) { ih = c.h * 0.7f; iw = ih * c.art->aspect; }
		float mid = c.h * 0.44f;
		draw(-iw * 0.5f, z, iw * 0.5f, z, mid - ih * 0.5f, mid + ih * 0.5f, tex, 0xffffff, c.bright, c.alpha);
	}
}

void CCoverFlow::Render()
{
	if (m_show <= 0.0f) return;
	int n = GamesRows_Count(m_source);
	if (n <= 0) return;
	m_frame++;
	Collect();
	if (!m_glow) MakeGlow();

	m_caseColor   = SkinColor(_T("InnerWall_01"), 1, 0x1e5a14);
	m_edgeColor   = SkinColor(_T("NavType"), 0, 0xbefa5e);

	// Nearest first, so they're also the first to decode.
	for (int d = 0; d <= LOAD_AHEAD; d++)
		for (int s = -1; s <= 1; s += 2) {
			GamesRow r;
			if ((d == 0 && s > 0) || !GamesRows_Get(m_source, m_cursor + d * s, &r) || r.game < 0) continue;
			const Art& a = FindArt(r.game);
			if (!a.path.empty()) Wanted(a.path);
		}

	float outer = g_nEffectAlpha;
	float ease = m_show * m_show * (3.0f - 2.0f * m_show);
	g_nEffectAlpha = outer * ease;

	// One unit is the screen's height: a plane that tall fills the view at a
	// distance of half the projection's vertical scale.
	D3DXMATRIX ahead;
	D3DXMatrixTranslation(&ahead, 0.0f, 0.0f, -0.5f * g_matProjection._22 - 0.15f * (1.0f - ease));
	TheseusPushWorld();
	TheseusIdentityWorld();
	// The camera lives in D3D's left handed space, the scene in a right handed
	// one, so its matrix is flipped on both sides.
	D3DXMATRIX flip, camera;
	D3DXMatrixScaling(&flip, 1.0f, 1.0f, -1.0f);
	D3DXMatrixMultiply(&camera, &flip, &g_cameraWorld);
	D3DXMatrixMultiply(&camera, &camera, &flip);
	TheseusMultWorld(&camera);
	TheseusMultWorld(&ahead);
	TheseusUpdateWorld();

	TheseusSetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	TheseusSetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	TheseusSetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	TheseusSetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	TheseusSetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	TheseusSetTexture(1, NULL);
	TheseusSetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
	TheseusSetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	TheseusSetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	TheseusSetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

	const float all[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	Cover flat;
	flat.at = D3DXVECTOR3(0.0f, 0.0f, 0.0f);
	flat.cosTurn = 1.0f;
	flat.sinTurn = 0.0f;

	// A dim floor for the covers to stand out from the room, then the glow.
	{
		D3DXVECTOR3 p[4] = { D3DXVECTOR3(-1.9f, 0.62f, -0.3f), D3DXVECTOR3(1.9f, 0.62f, -0.3f),
		                     D3DXVECTOR3(-1.9f, -0.62f, -0.3f), D3DXVECTOR3(1.9f, -0.62f, -0.3f) };
		Quad(flat, p, all, m_glow, Argb(0.85f, 0x000000, 1.0f), Argb(0.85f, 0x000000, 1.0f));
		D3DXVECTOR3 g[4] = { D3DXVECTOR3(-0.62f, 0.64f, -0.25f), D3DXVECTOR3(0.62f, 0.64f, -0.25f),
		                     D3DXVECTOR3(-0.62f, -0.50f, -0.25f), D3DXVECTOR3(0.62f, -0.50f, -0.25f) };
		Quad(flat, g, all, m_glow, Argb(0.55f, m_edgeColor, 1.0f), Argb(0.55f, m_edgeColor, 1.0f));
	}

	// Furthest out first, so nearer ones overlap them: the dashboard runs
	// without a depth buffer.
	int mid = (int)floorf(m_pos + 0.5f);
	for (int d = SIDE_COVERS; d >= 0; d--)
		for (int s = -1; s <= 1; s += 2) {
			int row = mid + d * s;
			GamesRow r;
			if ((d == 0 && s > 0) || !GamesRows_Get(m_source, row, &r)) continue;

			Cover c;
			Place((float)row - m_pos, c);
			if (c.alpha <= 0.0f) continue;
			c.art = NULL;
			c.isBox = false;
			if (r.game >= 0) {
				const Art& a = FindArt(r.game);
				c.isBox = a.isBox;
				if (!a.path.empty()) c.art = Wanted(a.path);
			}
			float aspect = (c.isBox && c.art && c.art->tex) ? c.art->aspect : CASE_ASPECT;
			c.h = COVER_H;
			c.w = c.h * aspect;
			if (c.w > COVER_MAX_W) { c.w = COVER_MAX_W; c.h = c.w / aspect; }
			DrawCover(c, true);
			DrawCover(c, false);
		}

	TheseusSetTexture(0, NULL);
	TheseusSetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);

	CGroup::Render();

	TheseusPopWorld();
	g_nEffectAlpha = outer;
	DropPictures(MAX_PICTURES);
}
