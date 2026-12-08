// AliasBrowser.aux2 を AviUtl2 なしで読み込んで動作確認するテスト用ホスト
// 使い方: harness.exe <aux2のパス> <スクリーンショット出力フォルダ>
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <stdio.h>
#include <string>
#include <map>
#include "plugin2.h"
#include "logger2.h"
#include "config2.h"
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comctl32.lib")

static HWND g_top, g_client;
static void (*g_dropHandler)(EDIT_SECTION*, LPCWSTR);

static void P(const wchar_t* fmt, ...) {
	wchar_t buf[2048];
	va_list ap; va_start(ap, fmt); vswprintf_s(buf, fmt, ap); va_end(ap);
	int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
	std::string s(n, 0);
	WideCharToMultiByte(CP_UTF8, 0, buf, -1, s.data(), n, nullptr, nullptr);
	fputs(s.c_str(), stdout); fflush(stdout);
}
static std::wstring W(const char* u8) {
	int n = MultiByteToWideChar(CP_UTF8, 0, u8, -1, nullptr, 0);
	std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, u8, -1, w.data(), n); w.resize(n ? n - 1 : 0); return w;
}

// ---- logger
static void LogFn(LOG_HANDLE*, LPCWSTR m) { P(L"[log] %s\n", m); }
static LOG_HANDLE g_logger = { LogFn, LogFn, LogFn, LogFn, LogFn };

// ---- config
static std::map<std::string, int> g_colors = {
	{"Background", 0x202020}, {"Text", 0xffffff}, {"TextDisable", 0x909090}, {"Grouping", 0x383838},
	{"ButtonBody", 0x606060}, {"ButtonBodySelect", 0x7070c0}, {"ButtonBodyPress", 0xa0a0a0}, {"WindowBorder", 0x585858},
};
static FONT_INFO g_fi = { L"Yu Gothic UI", 13.0f };
static CONFIG_HANDLE g_config = {
	L"C:\\ProgramData\\aviutl2",
	[](CONFIG_HANDLE*, LPCWSTR t) { return t; },
	[](CONFIG_HANDLE*, LPCWSTR, LPCWSTR t) { return t; },
	[](CONFIG_HANDLE*, LPCSTR) { return &g_fi; },
	[](CONFIG_HANDLE*, LPCSTR k) { auto it = g_colors.find(k); return it == g_colors.end() ? 0 : it->second; },
	[](CONFIG_HANDLE*, LPCSTR) { return 0; },
	[](CONFIG_HANDLE*, LPCSTR k, int) { auto it = g_colors.find(k); return it == g_colors.end() ? 0 : it->second; },
};

// ---- edit section (呼ばれた API を表示するだけ)
static EDIT_INFO g_info = {};
static bool g_hasFocus = true;
static bool g_mouseOnLayer = false;
static EDIT_SECTION g_sec = {};
static void InitSection() {
	g_info.layer = 2; g_info.frame = 30;
	g_sec.info = &g_info;
	g_sec.create_object_from_alias = [](LPCSTR alias, int layer, int frame, int length) -> OBJECT_HANDLE {
		std::string a(alias); std::string head = a.substr(0, std::min<size_t>(a.size(), 60));
		for (auto& c : head) if (c == '\r' || c == '\n') c = ' ';
		P(L"  create_object_from_alias(layer=%d, frame=%d, len=%d, bytes=%zu) head=\"%s\"\n", layer, frame, length, a.size(), W(head.c_str()).c_str());
		return layer >= 3 ? (OBJECT_HANDLE)0x100 : nullptr;	// レイヤー2は埋まっている想定
	};
	g_sec.find_object = [](int layer, int frame) -> OBJECT_HANDLE { P(L"  find_object(%d,%d)\n", layer, frame); return (OBJECT_HANDLE)0x200; };
	g_sec.get_object_layer_frame = [](OBJECT_HANDLE) { return OBJECT_LAYER_FRAME{ 1, 0, 100 }; };
	g_sec.get_focus_object = []() -> OBJECT_HANDLE { return g_hasFocus ? (OBJECT_HANDLE)0x300 : nullptr; };
	g_sec.set_focus_object = [](OBJECT_HANDLE o) { P(L"  set_focus_object(%p)\n", o); };
	g_sec.get_selected_object_num = []() { return 0; };
	g_sec.get_selected_object = [](int) -> OBJECT_HANDLE { return nullptr; };
	g_sec.get_mouse_layer_frame = [](int* l, int* f) { *l = 1; *f = 10; return g_mouseOnLayer; };
	g_sec.create_effect = [](OBJECT_HANDLE o, LPCWSTR name) -> EFFECT_HANDLE {
		P(L"  create_effect(%p, \"%s\")\n", o, name);
		return wcsstr(name, L"存在しない") ? nullptr : (EFFECT_HANDLE)0x400;
	};
	g_sec.set_effect_item_value = [](EFFECT_HANDLE, LPCWSTR item, LPCSTR value) {
		P(L"    set_effect_item_value(\"%s\", \"%s\")\n", item, W(value).c_str()); return true;
	};
}
static EDIT_HANDLE g_editHandle = {};

// ---- host
static void RegisterWindowClient(LPCWSTR name, HWND hwnd) {
	g_client = hwnd;
	LONG_PTR st = GetWindowLongPtrW(hwnd, GWL_STYLE);
	st = (st & ~WS_POPUP) | WS_CHILD | WS_VISIBLE;
	SetWindowLongPtrW(hwnd, GWL_STYLE, st);
	SetParent(hwnd, g_top);
	RECT rc; GetClientRect(g_top, &rc);
	MoveWindow(hwnd, 0, 0, rc.right, rc.bottom, TRUE);
	P(L"register_window_client(\"%s\")\n", name);
}

static void Pump(int ms) {
	DWORD end = GetTickCount() + ms;
	while (GetTickCount() < end) {
		MSG m;
		while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
		Sleep(10);
	}
}

static int GetEncoderClsid(const WCHAR* format, CLSID* pClsid) {
	UINT num = 0, size = 0;
	Gdiplus::GetImageEncodersSize(&num, &size);
	auto* info = (Gdiplus::ImageCodecInfo*)malloc(size);
	Gdiplus::GetImageEncoders(num, size, info);
	for (UINT j = 0; j < num; ++j) if (wcscmp(info[j].MimeType, format) == 0) { *pClsid = info[j].Clsid; free(info); return j; }
	free(info); return -1;
}

static void Capture(const std::wstring& file) {
	RECT rc; GetClientRect(g_top, &rc);
	HDC sdc = GetDC(g_top);
	HDC mdc = CreateCompatibleDC(sdc);
	HBITMAP bmp = CreateCompatibleBitmap(sdc, rc.right, rc.bottom);
	SelectObject(mdc, bmp);
	PrintWindow(g_top, mdc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
	{
		Gdiplus::Bitmap b(bmp, nullptr);
		CLSID png; GetEncoderClsid(L"image/png", &png);
		b.Save(file.c_str(), &png, nullptr);
	}
	DeleteDC(mdc); DeleteObject(bmp); ReleaseDC(g_top, sdc);
	P(L"captured %s\n", file.c_str());
}

static HWND FindChild(LPCWSTR cls) { return FindWindowExW(g_client, nullptr, cls, nullptr); }

static HTREEITEM FindItemBySuffix(HWND tree, HTREEITEM start, LPCWSTR suffix) {
	for (HTREEITEM h = start; h; h = TreeView_GetNextSibling(tree, h)) {
		wchar_t buf[512] = {};
		TVITEMW it = {}; it.mask = TVIF_TEXT; it.hItem = h; it.pszText = buf; it.cchTextMax = 512;
		TreeView_GetItem(tree, &it);
		size_t n = wcslen(buf), m = wcslen(suffix);
		if (n >= m && wcscmp(buf + n - m, suffix) == 0) return h;
		if (HTREEITEM c = TreeView_GetChild(tree, h)) if (HTREEITEM r = FindItemBySuffix(tree, c, suffix)) return r;
	}
	return nullptr;
}

static void PressEnterOn(HWND tree, HTREEITEM h) {
	TreeView_SelectItem(tree, h);
	SetFocus(tree);
	SendMessageW(tree, WM_KEYDOWN, VK_RETURN, 0);
	Pump(100);
}

int wmain(int argc, wchar_t** argv) {
	SetConsoleOutputCP(CP_UTF8);
	if (argc < 3) { P(L"usage: harness <aux2> <outdir>\n"); return 1; }
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	OleInitialize(nullptr);
	Gdiplus::GdiplusStartupInput gsi; ULONG_PTR tok; Gdiplus::GdiplusStartup(&tok, &gsi, nullptr);
	std::wstring out = argv[2];

	WNDCLASSW wc = {}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"HarnessTop";
	RegisterClassW(&wc);
	g_top = CreateWindowExW(0, L"HarnessTop", L"harness", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 100, 100, 420, 640, nullptr, nullptr, wc.hInstance, nullptr);
	ShowWindow(g_top, SW_SHOW);

	HMODULE dll = LoadLibraryW(argv[1]);
	if (!dll) { P(L"LoadLibrary failed %lu\n", GetLastError()); return 1; }
	auto initLog = (void(*)(LOG_HANDLE*))GetProcAddress(dll, "InitializeLogger");
	auto initCfg = (void(*)(CONFIG_HANDLE*))GetProcAddress(dll, "InitializeConfig");
	auto initPl = (bool(*)(DWORD))GetProcAddress(dll, "InitializePlugin");
	auto reg = (void(*)(HOST_APP_TABLE*))GetProcAddress(dll, "RegisterPlugin");
	auto uninit = (void(*)())GetProcAddress(dll, "UninitializePlugin");
	auto table = (COMMON_PLUGIN_TABLE* (*)())GetProcAddress(dll, "GetCommonPluginTable");
	auto reqver = (DWORD(*)())GetProcAddress(dll, "RequiredVersion");
	P(L"exports: log=%d cfg=%d init=%d reg=%d uninit=%d table=%d reqver=%d\n", !!initLog, !!initCfg, !!initPl, !!reg, !!uninit, !!table, !!reqver);
	if (table) P(L"plugin: %s / %s\n", table()->name, table()->information);

	InitSection();
	g_editHandle.call_edit_section_param = [](void* p, void (*f)(void*, EDIT_SECTION*)) { P(L"call_edit_section_param\n"); f(p, &g_sec); return true; };
	HOST_APP_TABLE host = {};
	host.register_window_client = RegisterWindowClient;
	host.create_edit_handle = []() { return &g_editHandle; };
	host.register_file_drop_handler = [](LPCWSTR name, LPCWSTR filter, void (*f)(EDIT_SECTION*, LPCWSTR)) {
		P(L"register_file_drop_handler(\"%s\", \"%s\")\n", name, filter); g_dropHandler = f;
	};

	initLog(&g_logger); initCfg(&g_config); initPl(2003300); reg(&host);
	Pump(500);
	Capture(out + L"\\01_initial.png");

	HWND search = FindChild(L"Edit");
	HWND tree = FindChild(WC_TREEVIEWW);
	P(L"search=%p tree=%p\n", search, tree);

	SetWindowTextW(search, L"雪");
	Pump(400);
	Capture(out + L"\\02_search_yuki.png");

	SetWindowTextW(search, L"トライトーン");	// ファイル名にはなく中身(effect.name)にだけある
	Pump(400);
	Capture(out + L"\\03_search_content.png");

	SetWindowTextW(search, L"");
	Pump(400);

	P(L"--- .effect を Enter で適用 (フォーカスあり)\n");
	if (HTREEITEM h = FindItemBySuffix(tree, TreeView_GetRoot(tree), L"tora2.effect")) PressEnterOn(tree, h);
	Pump(200);
	Capture(out + L"\\04_apply_effect.png");

	P(L"--- .effect を適用 (オブジェクト未選択)\n");
	g_hasFocus = false;
	if (HTREEITEM h = FindItemBySuffix(tree, TreeView_GetRoot(tree), L"tora2.effect")) PressEnterOn(tree, h);
	g_hasFocus = true;
	Pump(200);
	Capture(out + L"\\05_apply_effect_nofocus.png");

	P(L"--- .object を適用\n");
	if (HTREEITEM h = FindItemBySuffix(tree, TreeView_GetRoot(tree), L"a.object")) PressEnterOn(tree, h);
	Pump(200);
	Capture(out + L"\\06_apply_object.png");

	P(L"--- .effect を設定ダイアログにドロップ\n");
	g_mouseOnLayer = false;
	if (g_dropHandler) g_dropHandler(&g_sec, L"C:\\ProgramData\\aviutl2\\Alias\\初代から変換\\モーションタイルＴ.effect");
	P(L"--- .effect をタイムラインにドロップ (追加しないこと)\n");
	g_mouseOnLayer = true;
	if (g_dropHandler) g_dropHandler(&g_sec, L"C:\\ProgramData\\aviutl2\\Alias\\初代から変換\\モーションタイルＴ.effect");
	Pump(200);
	Capture(out + L"\\07_drop_timeline.png");

	uninit();
	P(L"done\n");
	return 0;
}
