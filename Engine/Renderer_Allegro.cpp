#include "Renderer_Allegro.hpp"
#include "GraphicsManager.hpp"
#include "Palette.hpp"
#include "DCC.hpp"
#include "DC6.hpp"
#include "FileSystem.hpp"
#include "Logging.hpp"
#include "../Shared/D2DebugLog.hpp"
#include "imgui.h"
#include "imgui_impl_allegro5.h"
#include <cstring>
#include <cstdio>
#include <cmath>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#define MKDIR(path) mkdir(path, 0755)
#endif

// From Input_Allegro.cpp
extern bool g_showImGuiOverlay;

// From EditorCompat/editor_globals.c: AnimData.d2 lookup (lazy-loaded)
extern "C" int editor_bridge_get_anim_info(const char *basePath, const char *cofName, long *fpd, long *speed);
extern "C" void editor_bridge_set_file_loader(int (*loader)(const char *path, char **buffer, long *buf_len));

/*
 *	Engine-FS file loader for game.exe's copy of EditorLib. Against a real
 *	install AnimData.d2 only exists inside MPQs; the editor's loose-file IO
 *	can't see those, so route through FS (homepath/basepath/modpath + MPQs).
 *	Mirrors EditorBridge_FileLoader in D2Client, which registers the loader
 *	for that module's separate EditorLib copy.
 */
extern "C" int Renderer_EditorFileLoader(const char *path, char **buffer, long *buf_len)
{
	fs_handle f;
	size_t size = FS::Open(path, &f, FS_READ, true);
	if (f == INVALID_HANDLE)
		return -1;
	if (size == 0)
	{
		FS::CloseFile(f);
		return -1;
	}

	char *buf = (char *)malloc(size + 1);
	if (buf == nullptr)
	{
		FS::CloseFile(f);
		return -1;
	}

	FS::Read(f, buf, 1, size);
	FS::CloseFile(f);
	buf[size] = '\0';

	*buffer = buf;
	*buf_len = (long)size;
	return 0;
}

///////////////////////////////////////////////////////
//
//	DCC Runtime Decode Helpers
//

// State for DCC decode callbacks (single-threaded, same pattern as GraphicsManager)
static ALLEGRO_BITMAP *g_dccDecodeBitmap = nullptr;
static D2Palette *g_dccDecodePalette = nullptr;
static std::vector<ALLEGRO_BITMAP *> *g_dccFrameBitmaps = nullptr;

static void *DCC_AllocCallback(unsigned int width, unsigned int height)
{
	g_dccDecodeBitmap = al_create_bitmap(width, height);
	if (g_dccDecodeBitmap)
	{
		ALLEGRO_BITMAP *prev = al_get_target_bitmap();
		al_set_target_bitmap(g_dccDecodeBitmap);
		al_clear_to_color(al_map_rgba(0, 0, 0, 0));
		al_set_target_bitmap(prev);
	}
	return (void *)g_dccDecodeBitmap;
}

static void DCC_DecodeCallback(void *pixels, void *extraData, int32_t frameNum,
	int32_t frameX, int32_t frameY, int32_t frameW, int32_t frameH)
{
	if (!pixels || !g_dccDecodeBitmap || frameW <= 0 || frameH <= 0)
		return;

	BYTE *srcPixels = (BYTE *)pixels;
	D2Palette *pal = g_dccDecodePalette;

	// Create individual frame bitmap
	ALLEGRO_BITMAP *frameBmp = al_create_bitmap(frameW, frameH);
	if (!frameBmp)
		return;

	ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap(frameBmp,
		ALLEGRO_PIXEL_FORMAT_ABGR_8888, ALLEGRO_LOCK_WRITEONLY);
	if (lr)
	{
		for (int32_t py = 0; py < frameH; py++)
		{
			uint32_t *dst = (uint32_t *)((char *)lr->data + py * lr->pitch);
			for (int32_t px = 0; px < frameW; px++)
			{
				BYTE idx = srcPixels[py * frameW + px];
				if (idx == 0)
				{
					dst[px] = 0x00000000; // transparent
				}
				else if (pal)
				{
					BYTE b = (*pal)[idx][0]; // pal.dat stores BGR
					BYTE g = (*pal)[idx][1];
					BYTE r = (*pal)[idx][2];
					dst[px] = 0xFF000000 | (b << 16) | (g << 8) | r; // ABGR
				}
				else
				{
					dst[px] = 0xFF000000 | (idx << 16) | (idx << 8) | idx;
				}
			}
		}
		al_unlock_bitmap(frameBmp);
	}

	if (g_dccFrameBitmaps && frameNum >= 0)
	{
		if (frameNum >= (int32_t)g_dccFrameBitmaps->size())
			g_dccFrameBitmaps->resize(frameNum + 1, nullptr);
		(*g_dccFrameBitmaps)[frameNum] = frameBmp;
	}
	else
	{
		al_destroy_bitmap(frameBmp);
	}
}

///////////////////////////////////////////////////////
//
//	PNG Path Resolution
//

bool Renderer_Allegro::ResolvePNGPath(const char *basePath, const char *dc6Path,
	int direction, int frame, int numDirections, char *outPath, size_t outLen)
{
	if (!basePath || !dc6Path || !outPath)
		return false;

	// Build: basePath + dc6Path (minus .dc6) + /frame.png
	char stripped[1024];
	snprintf(stripped, sizeof(stripped), "%s", dc6Path);

	// Strip .dc6 extension (case-insensitive)
	size_t len = strlen(stripped);
	if (len > 4)
	{
		char *ext = stripped + len - 4;
		if (ext[0] == '.' &&
			(ext[1] == 'd' || ext[1] == 'D') &&
			(ext[2] == 'c' || ext[2] == 'C') &&
			(ext[3] == '6'))
		{
			*ext = '\0';
		}
	}

	if (numDirections <= 1)
		snprintf(outPath, outLen, "%s%s/%d.png", basePath, stripped, frame);
	else
		snprintf(outPath, outLen, "%s%s/d%df%d.png", basePath, stripped, direction, frame);

	// Normalize backslashes to forward slashes (Allegro prefers forward slashes)
	for (char *p = outPath; *p; p++)
	{
		if (*p == '\\')
			*p = '/';
	}

	return true;
}

///////////////////////////////////////////////////////
//
//	Bitmap Cache
//

// Creates every directory component of a file path except the file itself
// (matches Tools/DC6Converter/dc6_to_png.cpp's MakeDirs), so al_save_bitmap
// can write into a subtree that doesn't exist yet on disk.
static void MakeDirsForFile(const char *path)
{
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++)
	{
		if (*p == '/' || *p == '\\')
		{
			char sep = *p;
			*p = '\0';
			MKDIR(tmp);
			*p = sep;
		}
	}
}

// Decodes one DC6 frame directly (palette-indexed -> ABGR) without going
// through a pre-converted PNG. Same conversion the proven-working
// dc6_to_png.exe and DCC_DecodeCallback use: pal.dat/pl2-derived palette
// stores BGR, index 0 is transparent.
static ALLEGRO_BITMAP *DecodeDC6FrameToBitmap(const char *dc6Path, int direction, int frame, D2Palette *pal)
{
	DC6Image image;
	DC6::LoadImage(dc6Path, &image);

	if ((DWORD)direction >= image.header.dwDirections || (DWORD)frame >= image.header.dwFrames)
	{
		DC6::UnloadImage(&image);
		return nullptr;
	}

	DWORD width = 0, height = 0, offX = 0, offY = 0;
	DC6::PollFrame(&image, direction, frame, &width, &height, &offX, &offY);

	size_t numPixels = 0;
	BYTE *pixels = DC6::GetPixelsAtFrame(&image, direction, frame, &numPixels);

	if (width == 0 || height == 0 || pixels == nullptr)
	{
		DC6::UnloadImage(&image);
		return nullptr;
	}

	ALLEGRO_BITMAP *bmp = al_create_bitmap((int)width, (int)height);
	if (!bmp)
	{
		DC6::UnloadImage(&image);
		return nullptr;
	}

	ALLEGRO_LOCKED_REGION *lr = al_lock_bitmap(bmp, ALLEGRO_PIXEL_FORMAT_ABGR_8888, ALLEGRO_LOCK_WRITEONLY);
	if (lr)
	{
		for (DWORD py = 0; py < height; py++)
		{
			uint32_t *dst = (uint32_t *)((char *)lr->data + py * lr->pitch);
			for (DWORD px = 0; px < width; px++)
			{
				BYTE idx = pixels[py * width + px];
				if (idx == 0 || !pal)
				{
					dst[px] = 0x00000000; // transparent
				}
				else
				{
					BYTE b = (*pal)[idx][0]; // pal.dat/pl2 stores BGR
					BYTE g = (*pal)[idx][1];
					BYTE r = (*pal)[idx][2];
					dst[px] = 0xFF000000 | (b << 16) | (g << 8) | r; // ABGR
				}
			}
		}
		al_unlock_bitmap(bmp);
	}

	DC6::UnloadImage(&image);
	return bmp;
}

ALLEGRO_BITMAP *Renderer_Allegro::LoadOrGetBitmap(const char *pngPath, const char *dc6Path, int direction, int frame)
{
	if (!pngPath)
		return nullptr;

	auto it = m_bitmapCache.find(pngPath);
	if (it != m_bitmapCache.end())
		return it->second;

	ALLEGRO_BITMAP *bmp = al_load_bitmap(pngPath);
	if (!bmp && dc6Path)
	{
		// No pre-converted PNG for this asset set (e.g. a fresh basepath like
		// a PD2-S12 install that only has the original MPQ-packed DC6 data,
		// not OpenD2's own bundled data/ folder's PNG cache). Decode the DC6
		// frame live instead of failing -- matches how the real client has
		// always worked (it never pre-converts to PNG at all), and lets
		// OpenD2 run against any asset set without an out-of-band conversion
		// pass. Cache the result to disk so future loads take the fast path.
		bmp = DecodeDC6FrameToBitmap(dc6Path, direction, frame, Pal::GetPalette(GetGlobalPalette()));
		if (bmp && Pal::IsRegistered(GetGlobalPalette()))
		{
			// Persist ONLY when the decode used the genuinely-requested palette.
			// If GetPalette substituted a fallback (requested palette missing
			// from this asset set), keep the bitmap in-memory-only: writing it
			// would permanently poison the disk cache with wrong-palette output
			// that later runs load verbatim, never re-decoding. (This exact
			// poisoning -- SKY absent in PD2 -> all-zero palette -> all-black
			// PNGs cached to disk -- was the root cause of the "solid black
			// screen": every layer of the pipeline was correct, faithfully
			// drawing black-on-black images from a poisoned cache.)
			MakeDirsForFile(pngPath);
			al_save_bitmap(pngPath, bmp);
		}
	}
	m_bitmapCache[pngPath] = bmp; // cache even if nullptr (avoid repeated load attempts)

	return bmp;
}

///////////////////////////////////////////////////////
//
//	AllegroRenderObject
//

AllegroRenderObject::AllegroRenderObject()
	: m_x(0), m_y(0), m_w(0), m_h(0),
	  m_type(RT_NONE), m_pRenderer(nullptr),
	  m_texture(nullptr), m_compositeBitmap(nullptr),
	  m_animFrames(nullptr), m_animFramesOwned(false), m_animFrameCount(0), m_animCurrentFrame(0),
	  m_lastDrawTime(0), m_animFramerate(25.0f), m_animLoop(true),
	  m_frameOffsetX(nullptr), m_frameOffsetY(nullptr), m_animScaleX(1.0f), m_animScaleY(1.0f),
	  m_tokenRef(nullptr), m_tokenMode(PLRMODE_TN), m_tokenHitClass(WC_HTH),
	  m_tokenDirection(0), m_tokenDirty(false),
	  m_tokenCacheCount(0), m_lastLoadedMode(-1), m_animFromCache(false),
	  m_finishCallbackCount(0), m_frameCallbackCount(0),
	  m_fontRef(nullptr), m_textColor(0),
	  m_textAlignX(0), m_textAlignY(0), m_textAlignW(0), m_textAlignH(0),
	  m_horzAlign(0), m_vertAlign(0),
	  m_colorR(1.0f), m_colorG(1.0f), m_colorB(1.0f), m_colorA(1.0f),
	  m_drawMode(0), m_palshift(0)
{
	memset(m_textBuf, 0, sizeof(m_textBuf));
	memset(m_tokenArmorLevel, 0, sizeof(m_tokenArmorLevel));
}

void AllegroRenderObject::Reset()
{
	// Destroy owned resources
	if (m_compositeBitmap)
	{
		al_destroy_bitmap(m_compositeBitmap);
		m_compositeBitmap = nullptr;
	}
	DetachAnimPointers();
	FreeTokenCache();
	if (m_animFrames)
	{
		if (m_animFramesOwned)
		{
			for (int i = 0; i < m_animFrameCount; i++)
			{
				if (m_animFrames[i])
					al_destroy_bitmap(m_animFrames[i]);
			}
		}
		free(m_animFrames);
		m_animFrames = nullptr;
	}
	m_animFramesOwned = false;
	if (m_frameOffsetX)
	{
		free(m_frameOffsetX);
		m_frameOffsetX = nullptr;
	}
	if (m_frameOffsetY)
	{
		free(m_frameOffsetY);
		m_frameOffsetY = nullptr;
	}

	m_type = RT_NONE;
	m_texture = nullptr;
	m_animFrameCount = 0;
	m_animCurrentFrame = 0;
	m_tokenRef = nullptr;
	m_tokenDirty = false;
	m_lastLoadedMode = -1;
	m_finishCallbackCount = 0;
	m_frameCallbackCount = 0;
	m_fontRef = nullptr;
	memset(m_textBuf, 0, sizeof(m_textBuf));
}

/*
 *	Release m_animFrames/m_frameOffset pointers respecting ownership:
 *	cache-backed pointers are just nulled (the cache owns them), owned
 *	frames are destroyed, PNG-cached frames are left alone.
 */
void AllegroRenderObject::DetachAnimPointers()
{
	if (m_animFromCache)
	{
		m_animFrames = nullptr;
		m_frameOffsetX = nullptr;
		m_frameOffsetY = nullptr;
		m_animFromCache = false;
		m_animFramesOwned = false;
		m_animFrameCount = 0;
	}
}

AllegroRenderObject::TokenAnimCache *AllegroRenderObject::FindTokenCache(int mode, int direction)
{
	for (int i = 0; i < m_tokenCacheCount; i++)
	{
		if (m_tokenCache[i].mode == mode && m_tokenCache[i].direction == direction)
			return &m_tokenCache[i];
	}
	return nullptr;
}

void AllegroRenderObject::FreeTokenCache()
{
	// Never leave attached pointers dangling into the cache
	DetachAnimPointers();

	for (int i = 0; i < m_tokenCacheCount; i++)
	{
		TokenAnimCache &entry = m_tokenCache[i];
		if (entry.frames)
		{
			for (int f = 0; f < entry.frameCount; f++)
			{
				if (entry.frames[f])
					al_destroy_bitmap(entry.frames[f]);
			}
			free(entry.frames);
		}
		if (entry.offsetX)
			free(entry.offsetX);
		if (entry.offsetY)
			free(entry.offsetY);
	}
	m_tokenCacheCount = 0;
	m_lastLoadedMode = -1;
}

///////////////////////////////////////////////////////
//
//	AttachTextureResource — single frame
//

void AllegroRenderObject::AttachTextureResource(IGraphicsReference *ref, int32_t frame)
{
	Reset();
	if (!ref || !m_pRenderer)
		return;

	const char *srcPath = ref->GetSourcePath();
	if (!srcPath)
		return;

	// Resolve PNG path
	char pngPath[1024];
	Renderer_Allegro::ResolvePNGPath(m_pRenderer->GetBasePath(), srcPath, 0, frame, 1, pngPath, sizeof(pngPath));

	m_texture = m_pRenderer->LoadOrGetBitmap(pngPath, srcPath, 0, frame);
	if (!m_texture)
		return;

	m_type = RT_TEXTURE;

	// Auto-size from bitmap if not set
	if (m_w <= 0)
		m_w = al_get_bitmap_width(m_texture);
	if (m_h <= 0)
		m_h = al_get_bitmap_height(m_texture);
}

///////////////////////////////////////////////////////
//
//	AttachCompositeTextureResource — stitched multi-frame
//

void AllegroRenderObject::AttachCompositeTextureResource(IGraphicsReference *ref, int32_t startFrame, int32_t endFrame)
{
	Reset();
	if (!ref || !m_pRenderer)
		return;

	const char *srcPath = ref->GetSourcePath();
	if (!srcPath)
		return;

	// Get total stitched dimensions
	uint32_t totalW = 0, totalH = 0;
	ref->GetGraphicsInfo(false, startFrame, endFrame, &totalW, &totalH);

	if (totalW == 0 || totalH == 0)
		return;

	// Determine grid layout by scanning frame widths (replicating StitchStats logic)
	int numFrames = (endFrame < 0) ? (int)ref->GetNumberOfFrames() : (endFrame - startFrame + 1);
	int tilesPerRow = 0;
	for (int i = 0; i < numFrames; i++)
	{
		uint32_t fw = 0;
		ref->GetGraphicsData(nullptr, startFrame + i, &fw, nullptr, nullptr, nullptr);
		tilesPerRow++;
		if (fw != 256) // MAX_DC6_CELL_SIZE
			break;
	}
	if (tilesPerRow == 0)
		tilesPerRow = 1;

	// Create the composite bitmap
	ALLEGRO_BITMAP *prevTarget = al_get_target_bitmap();
	m_compositeBitmap = al_create_bitmap(totalW, totalH);
	if (!m_compositeBitmap)
		return;

	al_set_target_bitmap(m_compositeBitmap);
	al_clear_to_color(al_map_rgba(0, 0, 0, 0));

	// Load and blit each frame
	for (int i = 0; i < numFrames; i++)
	{
		int col = i % tilesPerRow;
		int row = i / tilesPerRow;

		// Get frame dimensions for Y offset calculation
		uint32_t fh = 0;
		ref->GetGraphicsData(nullptr, startFrame + i, nullptr, &fh, nullptr, nullptr);

		float blitX = (float)(col * 256);
		float blitY = (float)(row * 255); // 255 matches DC6 stitch offset

		char pngPath[1024];
		Renderer_Allegro::ResolvePNGPath(m_pRenderer->GetBasePath(), srcPath,
			0, startFrame + i, 1, pngPath, sizeof(pngPath));

		ALLEGRO_BITMAP *frameBmp = m_pRenderer->LoadOrGetBitmap(pngPath, srcPath, 0, startFrame + i);
		if (frameBmp)
		{
			al_draw_bitmap(frameBmp, blitX, blitY, 0);
		}
	}

	al_set_target_bitmap(prevTarget);
	m_type = RT_COMPOSITE;

	if (m_w <= 0)
		m_w = (int)totalW;
	if (m_h <= 0)
		m_h = (int)totalH;
}

///////////////////////////////////////////////////////
//
//	AttachAnimationResource — multi-frame cycling
//

void AllegroRenderObject::AttachAnimationResource(IGraphicsReference *ref, bool bResetFrame)
{
	Reset();
	if (!ref || !m_pRenderer)
		return;

	const char *srcPath = ref->GetSourcePath();
	if (!srcPath)
		return;

	int frameCount = (int)ref->GetNumberOfFrames();
	if (frameCount <= 0)
		return;

	// Try PNG path first (pre-converted DC6 files)
	char pngTest[1024];
	Renderer_Allegro::ResolvePNGPath(m_pRenderer->GetBasePath(), srcPath,
		0, 0, 1, pngTest, sizeof(pngTest));

	ALLEGRO_BITMAP *testBmp = m_pRenderer->LoadOrGetBitmap(pngTest, srcPath, 0, 0);

	if (testBmp)
	{
		// PNG path — load all frames from pre-converted PNGs
		m_animFrames = (ALLEGRO_BITMAP **)calloc(frameCount, sizeof(ALLEGRO_BITMAP *));
		m_frameOffsetX = (int *)calloc(frameCount, sizeof(int));
		m_frameOffsetY = (int *)calloc(frameCount, sizeof(int));

		if (!m_animFrames || !m_frameOffsetX || !m_frameOffsetY)
			return;

		m_animFrameCount = frameCount;
		m_animFrames[0] = testBmp;

		uint32_t fw = 0, fh = 0;
		int32_t offX = 0, offY = 0;
		ref->GetGraphicsData(nullptr, 0, &fw, &fh, &offX, &offY);
		m_frameOffsetX[0] = offX;
		m_frameOffsetY[0] = offY;
		if (m_w <= 0 && testBmp)
		{
			m_w = al_get_bitmap_width(testBmp);
			m_h = al_get_bitmap_height(testBmp);
		}

		for (int i = 1; i < frameCount; i++)
		{
			char pngPath[1024];
			Renderer_Allegro::ResolvePNGPath(m_pRenderer->GetBasePath(), srcPath,
				0, i, 1, pngPath, sizeof(pngPath));
			m_animFrames[i] = m_pRenderer->LoadOrGetBitmap(pngPath, srcPath, 0, i);

			ref->GetGraphicsData(nullptr, i, &fw, &fh, &offX, &offY);
			m_frameOffsetX[i] = offX;
			m_frameOffsetY[i] = offY;
		}
	}
	else
	{
		// No PNGs — try runtime DCC decode
		std::vector<ALLEGRO_BITMAP *> decodedFrames;
		g_dccFrameBitmaps = &decodedFrames;
		g_dccDecodePalette = Pal::GetPalette(m_pRenderer->GetGlobalPalette());

		ref->LoadSingleDirection(0, DCC_AllocCallback, DCC_DecodeCallback);

		g_dccFrameBitmaps = nullptr;

		// Clean up the strip bitmap (we have individual frames now)
		if (g_dccDecodeBitmap)
		{
			al_destroy_bitmap(g_dccDecodeBitmap);
			g_dccDecodeBitmap = nullptr;
		}

		int decoded = (int)decodedFrames.size();
		if (decoded <= 0)
			return;

		m_animFrameCount = decoded;
		m_animFramesOwned = true; // DCC-decoded frames are owned, must destroy on reset
		m_animFrames = (ALLEGRO_BITMAP **)calloc(decoded, sizeof(ALLEGRO_BITMAP *));
		m_frameOffsetX = (int *)calloc(decoded, sizeof(int));
		m_frameOffsetY = (int *)calloc(decoded, sizeof(int));

		if (!m_animFrames || !m_frameOffsetX || !m_frameOffsetY)
			return;

		for (int i = 0; i < decoded; i++)
		{
			m_animFrames[i] = decodedFrames[i];

			uint32_t fw = 0, fh = 0;
			int32_t offX = 0, offY = 0;
			ref->GetGraphicsData(nullptr, i, &fw, &fh, &offX, &offY);
			m_frameOffsetX[i] = offX;
			m_frameOffsetY[i] = offY;

			if (i == 0 && m_w <= 0 && m_animFrames[i])
			{
				m_w = al_get_bitmap_width(m_animFrames[i]);
				m_h = al_get_bitmap_height(m_animFrames[i]);
			}
		}
	}

	if (bResetFrame)
	{
		m_animCurrentFrame = 0;
		m_lastDrawTime = al_get_time();
	}

	m_type = RT_ANIMATION;
}

///////////////////////////////////////////////////////
//
//	AttachTokenResource — multi-layer character rendering
//	Stores token ref and settings. Actual DCC loading deferred
//	to LoadTokenLayers() which is called on first Draw or when
//	mode/hitclass/armor changes.
//

void AllegroRenderObject::AttachTokenResource(ITokenReference *ref)
{
	Reset();
	if (!ref || !m_pRenderer)
		return;

	m_tokenRef = ref;
	m_tokenMode = PLRMODE_TN; // default
	m_tokenHitClass = WC_HTH; // default
	m_tokenDirection = 0;
	m_tokenDirty = true;
	m_type = RT_TOKEN;

	// Initialize all armor levels to "lit" (base appearance)
	for (int i = 0; i < COMP_MAX; i++)
		strncpy(m_tokenArmorLevel[i], "lit", sizeof(m_tokenArmorLevel[i]));
}

void AllegroRenderObject::LoadTokenLayers()
{
	if (!m_tokenRef || !m_pRenderer)
		return;

	bool modeChanged = (m_lastLoadedMode != m_tokenMode);
	int prevFrame = m_animCurrentFrame;

	if (m_type == RT_TOKEN && m_tokenRef && !strcmp(m_tokenRef->GetTokenName(), "PA"))
	{
		D2LOG(D2LogCat::Token, "WALK-DIAG: LoadTokenLayers ENTER mode=%d lastMode=%d modeChanged=%d dir=%d prevFrame=%d",
			m_tokenMode, m_lastLoadedMode, (int)modeChanged, m_tokenDirection, prevFrame);
	}

	// Release previous frames (cache-backed pointers are just detached)
	DetachAnimPointers();
	if (m_animFrames)
	{
		if (m_animFramesOwned)
		{
			for (int i = 0; i < m_animFrameCount; i++)
			{
				if (m_animFrames[i])
					al_destroy_bitmap(m_animFrames[i]);
			}
		}
		free(m_animFrames);
		m_animFrames = nullptr;
	}
	if (m_frameOffsetX) { free(m_frameOffsetX); m_frameOffsetX = nullptr; }
	if (m_frameOffsetY) { free(m_frameOffsetY); m_frameOffsetY = nullptr; }
	m_animFrameCount = 0;

	// m_tokenDirection is a DCC-local index (0..nDirs-1) for whatever mode set
	// it (see MapScreenDirToDcc in D2World.cpp), but nDirs can differ between
	// modes (e.g. town-neutral vs walk) — clamp so a stale direction from a
	// higher-direction-count mode can't index past this mode's DCC directions.
	int nDirs = m_tokenRef ? m_tokenRef->GetNumberOfDirections(m_tokenMode, m_tokenHitClass) : 1;
	int decodeDir = (nDirs > 0) ? (m_tokenDirection % nDirs) : 0;
	if (decodeDir < 0)
		decodeDir += nDirs;

	TokenAnimCache *entry = FindTokenCache(m_tokenMode, decodeDir);
	if (entry == nullptr)
		entry = DecodeTokenAnimation(decodeDir);

	m_tokenDirty = false;
	if (entry == nullptr || entry->frameCount <= 0)
		return;

	m_animFrames = entry->frames;
	m_frameOffsetX = entry->offsetX;
	m_frameOffsetY = entry->offsetY;
	m_animFrameCount = entry->frameCount;
	m_animFramesOwned = false;
	m_animFromCache = true;
	m_animFramerate = entry->framerate;
	m_animLoop = true;

	// A new mode is a new animation: restart it. A direction-only change
	// keeps the current frame so turning mid-walk doesn't stutter.
	m_animCurrentFrame = modeChanged ? 0 : (prevFrame % entry->frameCount);
	if (modeChanged)
		m_lastDrawTime = al_get_time();
	m_lastLoadedMode = m_tokenMode;

	if (m_w <= 0)
	{
		m_w = entry->w;
		m_h = entry->h;
	}
}

/*
 *	Decode all DCC component layers for the current (mode, direction) and
 *	composite them into a new cached frame set. Frame rate comes from
 *	AnimData.d2 — the original advances speed/256 frames per 25Hz tick
 *	(D2Common ANIM_AdvanceFrame, 8.8 fixed point) — falling back to 12 fps.
 */
AllegroRenderObject::TokenAnimCache *AllegroRenderObject::DecodeTokenAnimation(int decodeDir)
{
	// Evict everything if full (rare: appearance changes flush explicitly)
	if (m_tokenCacheCount >= MAX_TOKEN_CACHE)
		FreeTokenCache();

	// D2 render order for character components (back to front)
	static const int componentOrder[] = {
		COMP_LEGS, COMP_TORSO, COMP_HEAD, COMP_RIGHTARM, COMP_LEFTARM,
		COMP_RIGHTHAND, COMP_LEFTHAND, COMP_SHIELD
	};
	static const int NUM_COMPONENTS = 8;

	g_dccDecodePalette = Pal::GetPalette(m_pRenderer->GetGlobalPalette());

	// Decode each component layer separately
	struct LayerData {
		IGraphicsReference *graphic;
		std::vector<ALLEGRO_BITMAP *> frames;
	};
	LayerData layers[NUM_COMPONENTS];
	int maxFrames = 0;

	static const char *compNames[] = {"HD","TR","LG","RA","LA","RH","LH","SH","S1","S2","S3","S4","S5","S6","S7","S8"};

	D2LOG(D2LogCat::Token, "LoadTokenLayers: token=%s mode=%d hc=%d dir=%d (decode dir=%d)",
		m_tokenRef ? m_tokenRef->GetTokenName() : "?", m_tokenMode, m_tokenHitClass, m_tokenDirection, decodeDir);

	int foundCount = 0;
	for (int c = 0; c < NUM_COMPONENTS; c++)
	{
		int comp = componentOrder[c];
		layers[c].graphic = m_tokenRef->GetTokenGraphic(
			comp, m_tokenHitClass,
			m_tokenMode, m_tokenArmorLevel[comp]);

		if (!layers[c].graphic)
		{
			D2LOG_DEBUG(D2LogCat::Token, "  comp %d (%s): no graphic", comp, comp < 16 ? compNames[comp] : "?");
			continue;
		}

		g_dccFrameBitmaps = &layers[c].frames;
		layers[c].graphic->LoadSingleDirection(decodeDir,
			DCC_AllocCallback, DCC_DecodeCallback);
		g_dccFrameBitmaps = nullptr;

		if (g_dccDecodeBitmap)
		{
			al_destroy_bitmap(g_dccDecodeBitmap);
			g_dccDecodeBitmap = nullptr;
		}

		D2LOG(D2LogCat::Token, "  comp %d (%s): %d frames decoded", comp, comp < 16 ? compNames[comp] : "?", (int)layers[c].frames.size());
		foundCount++;

		if ((int)layers[c].frames.size() > maxFrames)
			maxFrames = (int)layers[c].frames.size();
	}

	D2LOG(D2LogCat::Token, "  Total: %d components found, %d max frames", foundCount, maxFrames);

	if (maxFrames <= 0)
	{
		D2LOG_ERROR(D2LogCat::Token, "  No frames decoded from any component!");
		return nullptr;
	}

	// Composite all layers into single frames.
	// Find the bounding box across all layers for each frame.
	ALLEGRO_BITMAP **frames = (ALLEGRO_BITMAP **)calloc(maxFrames, sizeof(ALLEGRO_BITMAP *));
	int *offsetX = (int *)calloc(maxFrames, sizeof(int));
	int *offsetY = (int *)calloc(maxFrames, sizeof(int));
	int entryW = 0, entryH = 0;

	if (!frames || !offsetX || !offsetY)
	{
		if (frames) free(frames);
		if (offsetX) free(offsetX);
		if (offsetY) free(offsetY);
		return nullptr;
	}

	for (int f = 0; f < maxFrames; f++)
	{
		// Find bounding box of all layers for this frame
		int minX = 9999, minY = 9999, maxX = -9999, maxY = -9999;
		bool anyLayer = false;

		for (int c = 0; c < NUM_COMPONENTS; c++)
		{
			if (!layers[c].graphic || f >= (int)layers[c].frames.size() || !layers[c].frames[f])
				continue;

			int32_t offX = 0, offY = 0;
			uint32_t fw = 0, fh = 0;
			layers[c].graphic->GetGraphicsData(nullptr, f, &fw, &fh, &offX, &offY, decodeDir);

			int lx = offX;
			int ly = offY;
			int lw = al_get_bitmap_width(layers[c].frames[f]);
			int lh = al_get_bitmap_height(layers[c].frames[f]);

			if (f == 0)
				D2LOG_DEBUG(D2LogCat::Token, "    comp %d: off=(%d,%d) bmp=%dx%d gfx=(%d,%d)",
					componentOrder[c], offX, offY, lw, lh, (int)fw, (int)fh);

			if (lx < minX) minX = lx;
			if (ly < minY) minY = ly;
			if (lx + lw > maxX) maxX = lx + lw;
			if (ly + lh > maxY) maxY = ly + lh;
			anyLayer = true;
		}

		if (!anyLayer)
			continue;

		int compW = maxX - minX;
		int compH = maxY - minY;
		if (compW <= 0 || compH <= 0)
			continue;

		offsetX[f] = minX;
		offsetY[f] = minY;

		if (f == 0)
			D2LOG(D2LogCat::Token, "  Frame 0 composite: %dx%d offset=(%d,%d)", compW, compH, minX, minY);

		ALLEGRO_BITMAP *composite = al_create_bitmap(compW, compH);
		if (!composite)
		{
			D2LOG_ERROR(D2LogCat::Token, "  al_create_bitmap(%d,%d) FAILED for frame %d", compW, compH, f);
			continue;
		}

		ALLEGRO_BITMAP *prevTarget = al_get_target_bitmap();
		al_set_target_bitmap(composite);
		al_clear_to_color(al_map_rgba(0, 0, 0, 0));

		// Draw layers back-to-front
		for (int c = 0; c < NUM_COMPONENTS; c++)
		{
			if (!layers[c].graphic || f >= (int)layers[c].frames.size() || !layers[c].frames[f])
				continue;

			int32_t offX = 0, offY = 0;
			uint32_t fw = 0, fh = 0;
			layers[c].graphic->GetGraphicsData(nullptr, f, &fw, &fh, &offX, &offY, decodeDir);

			al_draw_bitmap(layers[c].frames[f],
				(float)(offX - minX), (float)(offY - minY), 0);
		}

		al_set_target_bitmap(prevTarget);
		frames[f] = composite;

		if (f == 0)
		{
			entryW = compW;
			entryH = compH;
		}
	}

	// Free individual layer bitmaps (composited into the cached frames)
	for (int c = 0; c < NUM_COMPONENTS; c++)
	{
		for (auto *bmp : layers[c].frames)
		{
			if (bmp)
				al_destroy_bitmap(bmp);
		}
	}

	// Frame rate from AnimData.d2: speed/256 frames per 25Hz game tick
	float framerate = 12.0f;
	long animFpd = 0, animSpeed = 0;
	char cofName[16];
	snprintf(cofName, sizeof(cofName), "%s%s%s",
		m_tokenRef->GetTokenName(),
		m_tokenRef->GetModeName(m_tokenMode),
		m_tokenRef->GetHitclassName(m_tokenHitClass));
	if (editor_bridge_get_anim_info(m_pRenderer->GetBasePath(), cofName, &animFpd, &animSpeed) == 0 && animSpeed > 0)
	{
		framerate = 25.0f * (float)animSpeed / 256.0f;
	}
	D2LOG(D2LogCat::Token, "  AnimData %s: fpd=%ld speed=%ld -> %.1f fps",
		cofName, animFpd, animSpeed, framerate);

	TokenAnimCache &entry = m_tokenCache[m_tokenCacheCount++];
	entry.mode = m_tokenMode;
	entry.direction = decodeDir;
	entry.frames = frames;
	entry.offsetX = offsetX;
	entry.offsetY = offsetY;
	entry.frameCount = maxFrames;
	entry.framerate = framerate;
	entry.w = entryW;
	entry.h = entryH;
	return &entry;
}

///////////////////////////////////////////////////////
//
//	AttachFontResource + SetText (temporary: Allegro built-in font)
//

void AllegroRenderObject::AttachFontResource(IGraphicsReference *ref)
{
	m_fontRef = ref;
	m_type = RT_FONT_TEXT;
}

void AllegroRenderObject::SetText(const char16_t *text)
{
	if (text)
	{
		int i = 0;
		for (; text[i] && i < 511; i++)
			m_textBuf[i] = text[i];
		m_textBuf[i] = 0;
	}
	else
	{
		m_textBuf[0] = 0;
	}
}

void AllegroRenderObject::SetTextAlignment(int x, int y, int w, int h, int horzAlignment, int vertAlignment)
{
	m_textAlignX = x;
	m_textAlignY = y;
	m_textAlignW = w;
	m_textAlignH = h;
	m_horzAlign = horzAlignment;
	m_vertAlign = vertAlignment;
}

void AllegroRenderObject::SetTextColor(int color)
{
	m_textColor = color;
}

///////////////////////////////////////////////////////
//
//	Text color mapping (approximate D2 colors)
//

static void GetTextColorRGB(int color, float &r, float &g, float &b)
{
	static const float colors[][3] = {
		{1.0f, 1.0f, 1.0f},		// White
		{1.0f, 0.2f, 0.2f},		// Red
		{0.0f, 1.0f, 0.0f},		// BrightGreen
		{0.4f, 0.4f, 1.0f},		// Blue
		{0.78f, 0.64f, 0.18f},		// Gold
		{0.5f, 0.5f, 0.5f},		// Grey
		{0.0f, 0.0f, 0.0f},		// Black
		{0.78f, 0.64f, 0.18f},		// Unknown7 (gold)
		{1.0f, 0.6f, 0.0f},		// Orange
		{1.0f, 1.0f, 0.0f},		// Yellow
		{0.0f, 0.5f, 0.0f},		// DarkGreen
		{0.6f, 0.2f, 0.8f},		// Purple
		{0.0f, 0.8f, 0.0f},		// MediumGreen
		{1.0f, 1.0f, 1.0f},		// Overwhite
	};

	int idx = color;
	if (idx < 0 || idx > 13)
		idx = 0;

	r = colors[idx][0];
	g = colors[idx][1];
	b = colors[idx][2];
}

///////////////////////////////////////////////////////
//
//	Draw
//

void AllegroRenderObject::Draw()
{
	if (m_type == RT_NONE || !m_pRenderer)
		return;

	// Set blend mode and tint based on draw mode
	// D2 draw modes approximate the PL2 lookup table effects:
	//   0: Normal alpha blending
	//   1: 75% opaque (COF trans_b=0, pTrans75)
	//   2: 50% opaque (COF trans_b=1, pTrans50)
	//   3: Additive/screen blend (fire, lightning effects)
	//   4: Font/text rendering
	//   5: Shadow (dark translucent overlay)
	//   6: 25% opaque (COF trans_b=2, pTrans25)

	float effectAlpha = m_colorA;

	switch (m_drawMode)
	{
	case 1: // 75% opaque
		effectAlpha *= 0.75f;
		al_set_blender(ALLEGRO_ADD, ALLEGRO_ALPHA, ALLEGRO_INVERSE_ALPHA);
		break;
	case 2: // 50% opaque
		effectAlpha *= 0.50f;
		al_set_blender(ALLEGRO_ADD, ALLEGRO_ALPHA, ALLEGRO_INVERSE_ALPHA);
		break;
	case 3: // Additive blend (fire/lightning)
		al_set_blender(ALLEGRO_ADD, ALLEGRO_ONE, ALLEGRO_ONE);
		break;
	case 5: // Shadow
		effectAlpha *= 0.40f;
		al_set_blender(ALLEGRO_ADD, ALLEGRO_ALPHA, ALLEGRO_INVERSE_ALPHA);
		// Shadows are drawn dark
		break;
	case 6: // 25% opaque
		effectAlpha *= 0.25f;
		al_set_blender(ALLEGRO_ADD, ALLEGRO_ALPHA, ALLEGRO_INVERSE_ALPHA);
		break;
	default: // 0, 4, and anything else: standard alpha
		al_set_blender(ALLEGRO_ADD, ALLEGRO_ALPHA, ALLEGRO_INVERSE_ALPHA);
		break;
	}

	ALLEGRO_COLOR tint;
	if (m_drawMode == 5) // Shadow: dark tint
	{
		tint = al_map_rgba_f(0.0f, 0.0f, 0.0f, effectAlpha);
	}
	else
	{
		tint = al_map_rgba_f(
			m_colorR * effectAlpha,
			m_colorG * effectAlpha,
			m_colorB * effectAlpha,
			effectAlpha);
	}

	switch (m_type)
	{
	case RT_TEXTURE:
		if (m_texture)
		{
			int bmpW = al_get_bitmap_width(m_texture);
			int bmpH = al_get_bitmap_height(m_texture);
			if (m_w > 0 && m_h > 0 && (m_w != bmpW || m_h != bmpH))
			{
				al_draw_tinted_scaled_bitmap(m_texture, tint,
					0, 0, (float)bmpW, (float)bmpH,
					(float)m_x, (float)m_y, (float)m_w, (float)m_h, 0);
			}
			else
			{
				al_draw_tinted_bitmap(m_texture, tint, (float)m_x, (float)m_y, 0);
			}
		}
		break;

	case RT_COMPOSITE:
		if (m_compositeBitmap)
		{
			int bmpW = al_get_bitmap_width(m_compositeBitmap);
			int bmpH = al_get_bitmap_height(m_compositeBitmap);
			if (m_w > 0 && m_h > 0 && (m_w != bmpW || m_h != bmpH))
			{
				al_draw_tinted_scaled_bitmap(m_compositeBitmap, tint,
					0, 0, (float)bmpW, (float)bmpH,
					(float)m_x, (float)m_y, (float)m_w, (float)m_h, 0);
			}
			else
			{
				al_draw_tinted_bitmap(m_compositeBitmap, tint, (float)m_x, (float)m_y, 0);
			}
		}
		break;

	case RT_ANIMATION:
		if (m_animFrames && m_animCurrentFrame < m_animFrameCount)
		{
			ALLEGRO_BITMAP *frame = m_animFrames[m_animCurrentFrame];
			if (frame)
			{
				// DC6 frame offsetY anchors the frame's BOTTOM edge, not its
				// top: frames of a direction commonly vary in height (e.g. a
				// fire effect's flicker) while offsetY stays put, so a plain
				// m_y+offsetY (top-anchored) draw makes the bottom edge drift
				// by the full height delta between frames -- visible as the
				// whole sprite bobbing up and down. Subtracting this frame's
				// own height keeps the bottom edge fixed, matching every
				// other frame in the direction.
				if (m_animScaleX == 1.0f && m_animScaleY == 1.0f)
				{
					float drawX = (float)(m_x + m_frameOffsetX[m_animCurrentFrame]);
					float drawY = (float)(m_y + m_frameOffsetY[m_animCurrentFrame] - al_get_bitmap_height(frame));
					al_draw_tinted_bitmap(frame, tint, drawX, drawY, 0);
				}
				else
				{
					float bmpW = (float)al_get_bitmap_width(frame);
					float bmpH = (float)al_get_bitmap_height(frame);
					float scaledH = bmpH * m_animScaleY;
					float drawX = (float)m_x + m_frameOffsetX[m_animCurrentFrame] * m_animScaleX;
					float drawY = (float)m_y + m_frameOffsetY[m_animCurrentFrame] * m_animScaleY - scaledH;
					al_draw_tinted_scaled_bitmap(frame, tint, 0, 0, bmpW, bmpH,
						drawX, drawY, bmpW * m_animScaleX, scaledH, 0);
				}
			}

			AdvanceAnimation();
		}
		break;

	case RT_TOKEN:
		// Lazy-load DCC layers when dirty
		if (m_tokenDirty)
			LoadTokenLayers();

		// Render like RT_ANIMATION
		if (m_animFrames && m_animCurrentFrame < m_animFrameCount)
		{
			ALLEGRO_BITMAP *frame = m_animFrames[m_animCurrentFrame];
			if (frame)
			{
				float drawX = (float)(m_x + m_frameOffsetX[m_animCurrentFrame]);
				float drawY = (float)(m_y + m_frameOffsetY[m_animCurrentFrame]);
				al_draw_tinted_bitmap(frame, tint, drawX, drawY, 0);
			}

			AdvanceAnimation();
		}
		break;

	case RT_FONT_TEXT:
	{
		if (m_textBuf[0] == 0)
			break;

		ALLEGRO_FONT *font = m_pRenderer->GetBuiltinFont();
		if (!font)
			break;

		// Convert char16_t to char for Allegro's built-in font
		char narrowText[512];
		int i = 0;
		for (; m_textBuf[i] && i < 511; i++)
			narrowText[i] = (char)(m_textBuf[i] & 0x7F);
		narrowText[i] = 0;

		float tr, tg, tb;
		GetTextColorRGB(m_textColor, tr, tg, tb);

		// Calculate aligned position
		float drawX = (float)m_x;
		float drawY = (float)m_y;

		if (m_textAlignW > 0)
		{
			int textW = al_get_text_width(font, narrowText);
			if (m_horzAlign == 1) // ALIGN_CENTER
				drawX = (float)m_textAlignX + ((float)m_textAlignW - textW) / 2.0f;
			else if (m_horzAlign == 2) // ALIGN_RIGHT
				drawX = (float)(m_textAlignX + m_textAlignW) - textW;
			else
				drawX = (float)m_textAlignX;
		}

		if (m_textAlignH > 0)
		{
			int fontH = al_get_font_line_height(font);
			// Center vertically within the alignment rect
			drawY = (float)m_textAlignY + ((float)m_textAlignH - fontH) / 2.0f;
		}

		// Draw text with faux-bold (1px offset in X) to match D2's heavier look
		ALLEGRO_COLOR textColor = al_map_rgba_f(tr, tg, tb, m_colorA);
		al_draw_text(font, textColor, drawX, drawY, ALLEGRO_ALIGN_LEFT, narrowText);
		al_draw_text(font, textColor, drawX + 1, drawY, ALLEGRO_ALIGN_LEFT, narrowText);
		break;
	}

	default:
		break;
	}

	// Restore default blend mode
	al_set_blender(ALLEGRO_ADD, ALLEGRO_ALPHA, ALLEGRO_INVERSE_ALPHA);
}

///////////////////////////////////////////////////////
//
//	Property setters
//

void AllegroRenderObject::SetPalshift(BYTE palette)
{
	m_palshift = palette;
}

void AllegroRenderObject::SetDrawCoords(int x, int y, int w, int h)
{
	m_x = x;
	m_y = y;
	if (w > 0) m_w = w;
	if (h > 0) m_h = h;
}

void AllegroRenderObject::GetDrawCoords(int *x, int *y, int *w, int *h)
{
	if (x) *x = m_x;
	if (y) *y = m_y;
	if (w) *w = m_w;
	if (h) *h = m_h;
}

void AllegroRenderObject::SetColorModulate(float r, float g, float b, float a)
{
	m_colorR = r;
	m_colorG = g;
	m_colorB = b;
	m_colorA = a;
}

void AllegroRenderObject::SetDrawMode(int drawMode)
{
	m_drawMode = drawMode;
}

bool AllegroRenderObject::PixelPerfectDetection(int x, int y)
{
	ALLEGRO_BITMAP *bmp = nullptr;

	switch (m_type)
	{
	case RT_TEXTURE:
		bmp = m_texture;
		break;
	case RT_COMPOSITE:
		bmp = m_compositeBitmap;
		break;
	case RT_ANIMATION:
		if (m_animFrames && m_animCurrentFrame < m_animFrameCount)
			bmp = m_animFrames[m_animCurrentFrame];
		break;
	default:
		return false;
	}

	if (!bmp)
		return false;

	int localX = (int)((x - m_x) / m_animScaleX);
	int localY = (int)((y - m_y) / m_animScaleY);

	if (localX < 0 || localY < 0 ||
		localX >= al_get_bitmap_width(bmp) ||
		localY >= al_get_bitmap_height(bmp))
		return false;

	ALLEGRO_COLOR pixel = al_get_pixel(bmp, localX, localY);
	unsigned char r, g, b, a;
	al_unmap_rgba(pixel, &r, &g, &b, &a);
	return a > 0;
}

void AllegroRenderObject::SetFramerate(int framerate)
{
	m_animFramerate = (float)framerate;
}

void AllegroRenderObject::SetAnimationLoop(bool bLoop)
{
	m_animLoop = bLoop;
}

void AllegroRenderObject::SetAnimationScale(float scaleX, float scaleY)
{
	m_animScaleX = scaleX;
	m_animScaleY = scaleY;
}

/*
 *	Advance the current animation using a fixed-timestep accumulator.
 *	m_lastDrawTime only moves forward by whole frame durations, so partial
 *	frame time carries over between draws (the old code discarded it, which
 *	froze animations whenever the render rate exceeded the animation rate).
 *	Fires frame callbacks for each frame crossed and finish callbacks on wrap.
 */
void AllegroRenderObject::AdvanceAnimation()
{
	if (m_animFramerate <= 0 || m_animFrameCount <= 0)
		return;

	double now = al_get_time();
	if (m_lastDrawTime == 0)
	{
		m_lastDrawTime = now;
		return;
	}

	double frameDuration = 1.0 / (double)m_animFramerate;
	double delta = now - m_lastDrawTime;

	// Resync after a long stall (pause, level load) instead of fast-forwarding
	if (delta > 2.0)
	{
		m_lastDrawTime = now;
		return;
	}

	int framesToAdvance = (int)(delta / frameDuration);
	if (framesToAdvance <= 0)
		return;
	m_lastDrawTime += framesToAdvance * frameDuration;

	int next = m_animCurrentFrame + framesToAdvance;
	bool finished = (next >= m_animFrameCount);

	// Frame callbacks for every frame crossed this advance
	if (m_frameCallbackCount > 0)
	{
		for (int f = m_animCurrentFrame + 1; f <= next; f++)
		{
			int wrapped = m_animLoop ? (f % m_animFrameCount)
									 : (f >= m_animFrameCount ? m_animFrameCount - 1 : f);
			for (int i = 0; i < m_frameCallbackCount; i++)
			{
				if (m_frameCallbacks[i].frame == wrapped)
					m_frameCallbacks[i].callback(this, wrapped, m_frameCallbacks[i].extraData);
			}
		}
	}

	if (m_type == RT_TOKEN && m_tokenRef && !strcmp(m_tokenRef->GetTokenName(), "PA"))
	{
		D2LOG(D2LogCat::Token, "WALK-DIAG: AdvanceAnimation mode=%d dir=%d frame %d -> %d /%d framerate=%.1f",
			m_tokenMode, m_tokenDirection, m_animCurrentFrame,
			finished ? (m_animLoop ? (next % m_animFrameCount) : (m_animFrameCount - 1)) : next,
			m_animFrameCount, m_animFramerate);
	}

	if (finished)
	{
		m_animCurrentFrame = m_animLoop ? (next % m_animFrameCount) : (m_animFrameCount - 1);
		for (int i = 0; i < m_finishCallbackCount; i++)
			m_finishCallbacks[i].callback(this, m_finishCallbacks[i].extraData);
	}
	else
	{
		m_animCurrentFrame = next;
	}
}

void AllegroRenderObject::AddAnimationFinishedCallback(void *extraData, AnimationFinishCallback callback)
{
	if (callback == nullptr || m_finishCallbackCount >= MAX_FINISH_CALLBACKS)
		return;
	m_finishCallbacks[m_finishCallbackCount].callback = callback;
	m_finishCallbacks[m_finishCallbackCount].extraData = extraData;
	m_finishCallbackCount++;
}

void AllegroRenderObject::AddAnimationFrameCallback(int32_t frame, void *extraData, AnimationFrameCallback callback)
{
	if (callback == nullptr || m_frameCallbackCount >= MAX_FRAME_CALLBACKS)
		return;
	m_frameCallbacks[m_frameCallbackCount].callback = callback;
	m_frameCallbacks[m_frameCallbackCount].extraData = extraData;
	m_frameCallbacks[m_frameCallbackCount].frame = frame;
	m_frameCallbackCount++;
}

void AllegroRenderObject::RemoveAnimationFinishCallbacks()
{
	m_finishCallbackCount = 0;
}

void AllegroRenderObject::SetAnimationDirection(int direction)
{
	if (m_type == RT_TOKEN && direction != m_tokenDirection)
	{
		m_tokenDirection = direction;
		m_tokenDirty = true; // LoadTokenLayers re-resolves via the (mode,direction) cache
	}
	else
	{
		m_tokenDirection = direction;
	}
}

void AllegroRenderObject::SetTokenMode(int newMode)
{
	if (m_type == RT_TOKEN && newMode != m_tokenMode)
	{
		m_tokenMode = newMode;
		m_tokenDirty = true;
	}
	else
	{
		m_tokenMode = newMode;
	}
}

void AllegroRenderObject::SetTokenArmorLevel(int component, const char *armorLevel)
{
	if (component >= 0 && component < COMP_MAX && armorLevel)
	{
		if (strncmp(m_tokenArmorLevel[component], armorLevel, sizeof(m_tokenArmorLevel[component])) == 0)
			return; // unchanged — keep the composite cache
		strncpy(m_tokenArmorLevel[component], armorLevel, sizeof(m_tokenArmorLevel[component]) - 1);
		if (m_type == RT_TOKEN)
		{
			FreeTokenCache(); // appearance changed: cached composites are stale
			m_tokenDirty = true;
		}
	}
}

void AllegroRenderObject::SetTokenHitClass(int hitclass)
{
	if (m_type == RT_TOKEN && hitclass != m_tokenHitClass)
	{
		m_tokenHitClass = hitclass;
		FreeTokenCache(); // appearance changed: cached composites are stale
		m_tokenDirty = true;
	}
	else
	{
		m_tokenHitClass = hitclass;
	}
}

int AllegroRenderObject::GetTokenDirectionCount()
{
	if (m_type == RT_TOKEN && m_tokenRef != nullptr)
	{
		int nDirs = m_tokenRef->GetNumberOfDirections(m_tokenMode, m_tokenHitClass);
		if (nDirs > 0)
			return nDirs;
	}
	return 1;
}

///////////////////////////////////////////////////////
//
//	Renderer_Allegro
//

Renderer_Allegro::Renderer_Allegro(D2GameConfigStrc *pConfig, OpenD2ConfigStrc *pOpenConfig, ALLEGRO_DISPLAY *pDisplay)
	: m_pDisplay(pDisplay), m_pBuiltinFont(nullptr), m_currentPalette(PAL_ACT1), m_numAllocated(0)
{
	(void)pConfig;
	memset(m_objectInUse, 0, sizeof(m_objectInUse));
	memset(m_basePath, 0, sizeof(m_basePath));

	// Store basepath for PNG resolution
	if (pOpenConfig && pOpenConfig->szBasePath[0])
	{
		snprintf(m_basePath, sizeof(m_basePath), "%s", pOpenConfig->szBasePath);
		// Ensure trailing slash
		size_t len = strlen(m_basePath);
		if (len > 0 && m_basePath[len - 1] != '/' && m_basePath[len - 1] != '\\')
		{
			m_basePath[len] = '/';
			m_basePath[len + 1] = '\0';
		}
	}

	// Try to load Exocet font (authentic D2 font), fall back to built-in
	char fontPath[1024];
	snprintf(fontPath, sizeof(fontPath), "%sdata/assets/fonts/ExocetBlizzardMedium.otf", m_basePath);
	m_pBuiltinFont = al_load_font(fontPath, 18, 0);
	if (!m_pBuiltinFont)
	{
		Log::Print(PRIORITY_MESSAGE, "Could not load Exocet font from %s, using built-in", fontPath);
		m_pBuiltinFont = al_create_builtin_font();
	}
	else
	{
		Log::Print(PRIORITY_MESSAGE, "Loaded Exocet font from %s", fontPath);
	}

	// Register the engine-FS loader with THIS module's EditorLib copy so the
	// AnimData.d2 lookup (frame rates) can read from open MPQ archives.
	editor_bridge_set_file_loader(Renderer_EditorFileLoader);

	Log::Print(PRIORITY_MESSAGE, "Renderer_Allegro initialized (basePath: %s)", m_basePath);
}

Renderer_Allegro::~Renderer_Allegro()
{
	// Destroy all cached bitmaps
	for (auto &pair : m_bitmapCache)
	{
		if (pair.second)
			al_destroy_bitmap(pair.second);
	}
	m_bitmapCache.clear();

	// Reset all render objects (frees owned composites)
	for (int i = 0; i < MAX_RENDER_OBJECTS; i++)
	{
		if (m_objectInUse[i])
			m_renderObjects[i].Reset();
	}

	if (m_pBuiltinFont)
	{
		al_destroy_font(m_pBuiltinFont);
		m_pBuiltinFont = nullptr;
	}

	Log::Print(PRIORITY_MESSAGE, "Renderer_Allegro destroyed");
}

void Renderer_Allegro::Present()
{
	// ImGui frame — guard against context not being ready
	ImGuiContext *ctx = ImGui::GetCurrentContext();
	if (!ctx)
	{
		al_flip_display();
		return;
	}

	ImGui_ImplAllegro5_NewFrame();
	ImGui::NewFrame();

	if (g_showImGuiOverlay)
	{
		// Main editor panel
		ImGui::Begin("OpenD2 Editor", &g_showImGuiOverlay, ImGuiWindowFlags_MenuBar);

		if (ImGui::BeginMenuBar())
		{
			if (ImGui::BeginMenu("View"))
			{
				static bool showRenderer = true;
				static bool showLayers = true;
				static bool showDemo = false;
				ImGui::MenuItem("Renderer Info", nullptr, &showRenderer);
				ImGui::MenuItem("Layer Controls", nullptr, &showLayers);
				ImGui::MenuItem("ImGui Demo", nullptr, &showDemo);
				ImGui::EndMenu();
			}
			ImGui::EndMenuBar();
		}

		// Renderer info section
		if (ImGui::CollapsingHeader("Renderer", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Text("Render Objects: %d / %d", m_numAllocated, MAX_RENDER_OBJECTS);
			ImGui::Text("Cached Bitmaps: %d", (int)m_bitmapCache.size());
			ImGui::Text("Palette: %d", (int)m_currentPalette);
			ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
		}

		// Layer visibility controls (placeholder for Phase 8 editor integration)
		if (ImGui::CollapsingHeader("Layer Controls"))
		{
			static bool showFloors = true, showWalls = true, showShadows = true;
			static bool showObjects = true, showPaths = false;
			ImGui::Checkbox("Floors (F1)", &showFloors);
			ImGui::Checkbox("Walls (F2)", &showWalls);
			ImGui::Checkbox("Shadows (F3)", &showShadows);
			ImGui::Checkbox("Objects (F4)", &showObjects);
			ImGui::Checkbox("Paths (F5)", &showPaths);
			ImGui::Text("(Layer toggles not yet wired to renderer)");
		}

		// Tile info (placeholder)
		if (ImGui::CollapsingHeader("Tile Info"))
		{
			ImGui::Text("Click a tile to inspect");
			ImGui::Text("(Tile selection not yet implemented)");
		}

		// Bitmap cache browser
		if (ImGui::CollapsingHeader("Bitmap Cache"))
		{
			ImGui::Text("Total: %d bitmaps", (int)m_bitmapCache.size());
			static char filterBuf[128] = "";
			ImGui::InputText("Filter", filterBuf, sizeof(filterBuf));

			ImGui::BeginChild("CacheList", ImVec2(0, 200), true);
			for (auto &pair : m_bitmapCache)
			{
				if (pair.second)
				{
					if (filterBuf[0] == '\0' || pair.first.find(filterBuf) != std::string::npos)
					{
						ImGui::Text("%s (%dx%d)", pair.first.c_str(),
							al_get_bitmap_width(pair.second), al_get_bitmap_height(pair.second));
					}
				}
			}
			ImGui::EndChild();
		}

		ImGui::End();
	}

	ImGui::Render();
	ImGui_ImplAllegro5_RenderDrawData(ImGui::GetDrawData());

	al_flip_display();
}

void Renderer_Allegro::Clear()
{
	al_set_target_backbuffer(m_pDisplay);
	al_clear_to_color(al_map_rgb(0, 0, 0));
}

void Renderer_Allegro::SetGlobalPalette(const D2Palettes palette)
{
	m_currentPalette = palette;
}

D2Palettes Renderer_Allegro::GetGlobalPalette()
{
	return m_currentPalette;
}

IRenderObject *Renderer_Allegro::AllocateObject(int stage)
{
	(void)stage;
	for (int i = 0; i < MAX_RENDER_OBJECTS; i++)
	{
		if (!m_objectInUse[i])
		{
			m_objectInUse[i] = true;
			m_renderObjects[i] = AllegroRenderObject();
			m_renderObjects[i].m_pRenderer = this;
			m_numAllocated++;
			return &m_renderObjects[i];
		}
	}
	Log::Print(PRIORITY_MESSAGE, "Renderer_Allegro: AllocateObject failed - pool full (%d)", MAX_RENDER_OBJECTS);
	return nullptr;
}

void Renderer_Allegro::Remove(IRenderObject *Object)
{
	if (Object == nullptr)
		return;

	AllegroRenderObject *obj = static_cast<AllegroRenderObject *>(Object);
	int index = (int)(obj - m_renderObjects);

	if (index >= 0 && index < MAX_RENDER_OBJECTS && m_objectInUse[index])
	{
		obj->Reset();
		m_objectInUse[index] = false;
		m_numAllocated--;
	}
}

void Renderer_Allegro::DeleteLoadedGraphicsData(void *loadedData, IGraphicsReference *ref)
{
	(void)ref;
	if (loadedData)
		free(loadedData);
}

void Renderer_Allegro::DrawRectangle(float x, float y, float w, float h, float strokeWidth,
	float *strokeColor, float *fillColor)
{
	al_set_target_backbuffer(m_pDisplay);

	if (fillColor)
	{
		al_draw_filled_rectangle(x, y, x + w, y + h,
			al_map_rgba_f(fillColor[0], fillColor[1], fillColor[2], fillColor[3]));
	}
	if (strokeColor && strokeWidth > 0)
	{
		al_draw_rectangle(x, y, x + w, y + h,
			al_map_rgba_f(strokeColor[0], strokeColor[1], strokeColor[2], strokeColor[3]),
			strokeWidth);
	}
}

void Renderer_Allegro::DrawLine(float x1, float x2, float y1, float y2, float strokeWidth,
	float *strokeColor)
{
	if (strokeColor)
	{
		al_set_target_backbuffer(m_pDisplay);
		al_draw_line(x1, y1, x2, y2,
			al_map_rgba_f(strokeColor[0], strokeColor[1], strokeColor[2], strokeColor[3]),
			strokeWidth);
	}
}
