#include "EditorBridge.hpp"
#include "D2Client.hpp"

static bool s_editorBridgeInited = false;
static RGBA_PALETTE s_editorPalette;

/*
 *	File loader handed to the editor bridge: resolves through the engine's
 *	filesystem (homepath/basepath/modpath search + open MPQ archives), which
 *	the editor's own IO cannot do — against a real install every DS1/DT1
 *	lives inside an MPQ, not loose on disk. Returns 0 and a malloc'd,
 *	NUL-terminated buffer on success.
 */
extern "C" int EditorBridge_FileLoader(const char *path, char **buffer, long *buf_len)
{
	fs_handle f;
	size_t size = engine->FS_Open(path, &f, FS_READ, true);
	if (f == INVALID_HANDLE)
		return -1;
	if (size == 0)
	{
		engine->FS_CloseFile(f);
		return -1;
	}

	char *buf = (char *)malloc(size + 1);
	if (buf == nullptr)
	{
		engine->FS_CloseFile(f);
		return -1;
	}

	engine->FS_Read(f, buf, 1, size);
	engine->FS_CloseFile(f);
	buf[size] = '\0';

	*buffer = buf;
	*buf_len = (long)size;
	return 0;
}

void EnsureEditorBridgeInit()
{
	if (!s_editorBridgeInited)
	{
		editor_bridge_init(openConfig->szBasePath);
		editor_bridge_set_file_loader(EditorBridge_FileLoader);
		s_editorBridgeInited = true;
	}
}

/*
 *	Update the editor's a5_current_palette from OpenD2's engine palette.
 *	OpenD2's D2Palette is BYTE[256][3] in BGR order.
 *	The editor expects RGBA_PALETTE with RGBA_COLOR entries.
 *	Call this when the act/palette changes.
 */
void EditorBridge_SetPalette(int act)
{
	D2Palette *pal = engine->PAL_GetPalette(act < 5 ? act : 0);
	if (pal == nullptr)
	{
		// Grayscale fallback
		for (int i = 0; i < 256; i++)
		{
			s_editorPalette.colors[i].r = (uint8_t)i;
			s_editorPalette.colors[i].g = (uint8_t)i;
			s_editorPalette.colors[i].b = (uint8_t)i;
			s_editorPalette.colors[i].a = (i == 0) ? 0 : 255;
		}
	}
	else
	{
		for (int i = 0; i < 256; i++)
		{
			// D2Palette stores BGR
			s_editorPalette.colors[i].b = (*pal)[i][0];
			s_editorPalette.colors[i].g = (*pal)[i][1];
			s_editorPalette.colors[i].r = (*pal)[i][2];
			s_editorPalette.colors[i].a = (i == 0) ? 0 : 255;
		}
	}
	a5_current_palette = &s_editorPalette;
}
