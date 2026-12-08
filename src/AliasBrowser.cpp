//----------------------------------------------------------------------------------
//	エイリアスブラウザ (AliasBrowser.aux2) for AviUtl ExEdit2
//	Alias フォルダの .object / .effect をツリー表示し、検索・適用する汎用プラグイン
//----------------------------------------------------------------------------------
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#define ISOLATION_AWARE_ENABLED 1
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <stdint.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "plugin2.h"
#include "logger2.h"
#include "config2.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#define PLUGIN_NAME L"エイリアスブラウザ"
#define PLUGIN_VERSION L"1.0.1"
#define WINDOW_CLASS L"AliasBrowserWindow_aux2"

//----------------------------------------------------------------------------------
//	グローバル
//----------------------------------------------------------------------------------
static HINSTANCE g_hinst;
static EDIT_HANDLE* g_edit;
static LOG_HANDLE* g_log;
static CONFIG_HANDLE* g_config;

static HWND g_hwnd, g_tree, g_search, g_btnContent, g_btnRefresh;
static HFONT g_font, g_fontBold;
static int g_dpi = 96;

static COLORREF g_colBk, g_colText, g_colTextDim, g_colEditBk, g_colBtn, g_colBtnOn, g_colBorder;
static COLORREF g_colObject, g_colEffect, g_colFolder, g_colError, g_colOk;
static HBRUSH g_brBk, g_brEdit;

static std::wstring g_aliasRoot;
static std::wstring g_iniPath;
static bool g_contentSearch = true;
static std::set<std::wstring> g_collapsed;	// 折りたたまれているフォルダ (Alias からの相対パス)
static std::wstring g_selectedRel;
static bool g_rebuilding = false;
static bool g_filtering = false;

static std::wstring g_status;
static int g_statusKind = 0;	// 0:通常 1:成功 2:エラー

static HANDLE g_watchThread, g_watchStop;

enum {
	IDC_SEARCH = 1001,
	IDC_TREE,
	IDC_BTN_CONTENT,
	IDC_BTN_REFRESH,
	ID_TIMER_SEARCH = 1,
	ID_TIMER_RESCAN = 2,
	WM_APP_FS_CHANGED = WM_APP + 1,
	IDM_APPLY = 2001,
	IDM_SHOW_IN_EXPLORER,
	IDM_OPEN_TEXT,
	IDM_COPY_PATH,
	IDM_OPEN_FOLDER,
	IDM_OPEN_ROOT,
	IDM_EXPAND_ALL,
	IDM_COLLAPSE_ALL,
	IDM_RELOAD,
};

//----------------------------------------------------------------------------------
//	データモデル
//----------------------------------------------------------------------------------
enum class Kind { Folder, Object, Effect };

struct Node {
	Kind kind = Kind::Folder;
	std::wstring name;		// 表示名 (ファイル名)
	std::wstring path;		// フルパス
	std::wstring rel;		// Alias からの相対パス
	std::vector<std::unique_ptr<Node>> children;
	std::vector<std::wstring> effects;	// effect.name の値 (重複除去・出現順)
	std::wstring haystack;				// 中身検索用 (effect.name と全ての値)
	int objectCount = 0;				// .object に含まれるオブジェクト数
};
static std::unique_ptr<Node> g_rootNode;

//----------------------------------------------------------------------------------
//	ユーティリティ
//----------------------------------------------------------------------------------
static int Scale(int v) { return MulDiv(v, g_dpi, 96); }

static std::wstring Utf8ToWide(const std::string& s, bool* ok = nullptr) {
	if (ok) *ok = true;
	if (s.empty()) return {};
	int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
	UINT cp = CP_UTF8;
	DWORD flags = MB_ERR_INVALID_CHARS;
	if (n <= 0) {	// UTF-8 でなければ Shift_JIS とみなす
		if (ok) *ok = false;
		cp = 932;
		flags = 0;
		n = MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), nullptr, 0);
		if (n <= 0) return {};
	}
	std::wstring w(n, L'\0');
	MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), w.data(), n);
	return w;
}

static std::string WideToUtf8(const std::wstring& w) {
	if (w.empty()) return {};
	int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s(n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
	return s;
}

static bool ReadFileBytes(const std::wstring& path, std::string& out) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return false;
	out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	if (out.size() >= 3 && (unsigned char)out[0] == 0xEF && (unsigned char)out[1] == 0xBB && (unsigned char)out[2] == 0xBF) {
		out.erase(0, 3);
	}
	return true;
}

// エイリアスファイルを UTF-8 で読む (Shift_JIS なら UTF-8 に変換)
static bool ReadAliasUtf8(const std::wstring& path, std::string& out) {
	std::string raw;
	if (!ReadFileBytes(path, raw)) return false;
	bool ok = true;
	std::wstring w = Utf8ToWide(raw, &ok);
	out = ok ? raw : WideToUtf8(w);
	return true;
}

static std::wstring Trim(const std::wstring& s) {
	size_t a = s.find_first_not_of(L" \t\r\n");
	if (a == std::wstring::npos) return {};
	size_t b = s.find_last_not_of(L" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::string TrimA(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return {};
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static COLORREF FromCode(int code, COLORREF def) {
	if (code == 0) return def;
	return RGB((code >> 16) & 0xff, (code >> 8) & 0xff, code & 0xff);
}

static COLORREF StyleColor(LPCSTR key, COLORREF def) {
	if (!g_config || !g_config->get_color_code) return def;
	return FromCode(g_config->get_color_code(g_config, key), def);
}

static COLORREF ParseHexColor(const std::wstring& s, COLORREF def) {
	if (s.size() != 6) return def;
	wchar_t* end = nullptr;
	unsigned long v = wcstoul(s.c_str(), &end, 16);
	if (!end || *end) return def;
	return RGB((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
}

// 大文字小文字・全角半角・ひらがなカタカナを区別しない部分一致
static bool ContainsFuzzy(const std::wstring& hay, const std::wstring& needle) {
	if (needle.empty()) return true;
	if (hay.empty()) return false;
	int r = FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
		FIND_FROMSTART | LINGUISTIC_IGNORECASE | NORM_IGNOREWIDTH | NORM_IGNOREKANATYPE,
		hay.c_str(), (int)hay.size(), needle.c_str(), (int)needle.size(), nullptr, nullptr, nullptr, 0);
	return r >= 0;
}

static std::vector<std::wstring> SplitTerms(const std::wstring& s) {
	std::vector<std::wstring> terms;
	std::wstring cur;
	for (wchar_t c : s) {
		if (c == L' ' || c == L'\t' || c == L'\x3000') {
			if (!cur.empty()) terms.push_back(cur), cur.clear();
		} else {
			cur += c;
		}
	}
	if (!cur.empty()) terms.push_back(cur);
	return terms;
}

static void Log(LPCWSTR msg) {
	if (g_log) g_log->log(g_log, msg);
}

static void SetStatus(const std::wstring& s, int kind) {
	g_status = s;
	g_statusKind = kind;
	if (g_hwnd) {
		RECT rc;
		GetClientRect(g_hwnd, &rc);
		rc.top = rc.bottom - Scale(24);
		InvalidateRect(g_hwnd, &rc, TRUE);
	}
}

//----------------------------------------------------------------------------------
//	設定 (DLL と同名の .ini に保存)
//----------------------------------------------------------------------------------
static void EnsureUnicodeIni() {
	if (GetFileAttributesW(g_iniPath.c_str()) != INVALID_FILE_ATTRIBUTES) return;
	HANDLE h = CreateFileW(g_iniPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return;
	const WORD bom = 0xFEFF;
	DWORD w;
	WriteFile(h, &bom, sizeof(bom), &w, nullptr);
	CloseHandle(h);
}

static std::wstring IniGet(LPCWSTR key, LPCWSTR def) {
	std::vector<wchar_t> buf(65536);
	GetPrivateProfileStringW(L"AliasBrowser", key, def, buf.data(), (DWORD)buf.size(), g_iniPath.c_str());
	return buf.data();
}

static void IniSet(LPCWSTR key, const std::wstring& value) {
	EnsureUnicodeIni();
	WritePrivateProfileStringW(L"AliasBrowser", key, value.c_str(), g_iniPath.c_str());
}

static void LoadSettings() {
	g_contentSearch = IniGet(L"ContentSearch", L"1") != L"0";
	g_collapsed.clear();
	std::wstring c = IniGet(L"Collapsed", L"");
	size_t pos = 0;
	while (pos <= c.size()) {
		size_t e = c.find(L'|', pos);
		if (e == std::wstring::npos) e = c.size();
		if (e > pos) g_collapsed.insert(c.substr(pos, e - pos));
		pos = e + 1;
	}
	g_colObject = ParseHexColor(IniGet(L"ObjectColor", L""), RGB(0x78, 0xB4, 0xFF));
	g_colEffect = ParseHexColor(IniGet(L"EffectColor", L""), RGB(0xFF, 0xB4, 0x5A));
	std::wstring root = IniGet(L"AliasFolder", L"");
	if (!root.empty()) g_aliasRoot = root;
}

static void SaveCollapsed() {
	std::wstring s;
	for (auto& c : g_collapsed) {
		if (!s.empty()) s += L'|';
		s += c;
	}
	IniSet(L"Collapsed", s);
}

//----------------------------------------------------------------------------------
//	スキャン
//----------------------------------------------------------------------------------
static void ParseAliasInfo(Node& n) {
	std::string raw;
	if (!ReadAliasUtf8(n.path, raw)) return;
	std::wstring text = Utf8ToWide(raw);
	size_t pos = 0;
	std::wstring hay;
	while (pos < text.size()) {
		size_t e = text.find(L'\n', pos);
		if (e == std::wstring::npos) e = text.size();
		std::wstring line = Trim(text.substr(pos, e - pos));
		pos = e + 1;
		if (line.empty()) continue;
		if (line[0] == L'[') {
			// [Object] / [0] などはオブジェクトの単位
			if (line == L"[Object]") n.objectCount = std::max(n.objectCount, 1);
			else if (line.find(L'.') == std::wstring::npos && line.size() > 2 && iswdigit(line[1])) n.objectCount++;
			continue;
		}
		size_t eq = line.find(L'=');
		if (eq == std::wstring::npos) continue;
		std::wstring key = Trim(line.substr(0, eq));
		std::wstring val = Trim(line.substr(eq + 1));
		if (key == L"effect.name") {
			if (std::find(n.effects.begin(), n.effects.end(), val) == n.effects.end()) n.effects.push_back(val);
		}
		if (!val.empty()) {
			hay += val;
			hay += L'\n';
		}
	}
	n.haystack = hay;
}

static void ScanDir(Node& dir, int depth) {
	if (depth > 8) return;
	WIN32_FIND_DATAW fd;
	std::wstring pattern = dir.path + L"\\*";
	HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		std::wstring name = fd.cFileName;
		if (name == L"." || name == L"..") continue;
		auto n = std::make_unique<Node>();
		n->name = name;
		n->path = dir.path + L"\\" + name;
		n->rel = dir.rel.empty() ? name : dir.rel + L"\\" + name;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			n->kind = Kind::Folder;
			ScanDir(*n, depth + 1);
		} else {
			LPCWSTR ext = PathFindExtensionW(name.c_str());
			if (_wcsicmp(ext, L".object") == 0) n->kind = Kind::Object;
			else if (_wcsicmp(ext, L".effect") == 0) n->kind = Kind::Effect;
			else continue;
			ParseAliasInfo(*n);
		}
		dir.children.push_back(std::move(n));
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	std::sort(dir.children.begin(), dir.children.end(), [](const std::unique_ptr<Node>& a, const std::unique_ptr<Node>& b) {
		// フォルダ → .object → .effect の順、同じ種類の中は名前順
		auto rank = [](Kind k) { return k == Kind::Folder ? 0 : k == Kind::Object ? 1 : 2; };
		int ra = rank(a->kind), rb = rank(b->kind);
		if (ra != rb) return ra < rb;
		return StrCmpLogicalW(a->name.c_str(), b->name.c_str()) < 0;
	});
}

static void ScanAll() {
	auto root = std::make_unique<Node>();
	root->kind = Kind::Folder;
	root->path = g_aliasRoot;
	ScanDir(*root, 0);
	g_rootNode = std::move(root);
}

//----------------------------------------------------------------------------------
//	ツリー構築
//----------------------------------------------------------------------------------
static bool MatchFile(const Node& n, const std::vector<std::wstring>& terms) {
	for (auto& t : terms) {
		if (ContainsFuzzy(n.name, t)) continue;
		if (g_contentSearch && ContainsFuzzy(n.haystack, t)) continue;
		return false;
	}
	return true;
}

static bool MatchName(const Node& n, const std::vector<std::wstring>& terms) {
	for (auto& t : terms) {
		if (!ContainsFuzzy(n.name, t)) return false;
	}
	return true;
}

static HTREEITEM InsertNode(HTREEITEM parent, Node* n) {
	TVINSERTSTRUCTW is = {};
	is.hParent = parent;
	is.hInsertAfter = TVI_LAST;
	is.item.mask = TVIF_TEXT | TVIF_PARAM;
	is.item.pszText = (LPWSTR)n->name.c_str();
	is.item.lParam = (LPARAM)n;
	return TreeView_InsertItem(g_tree, &is);
}

static int AddChildren(HTREEITEM parent, Node* dir, const std::vector<std::wstring>& terms, bool showAll, HTREEITEM* selItem) {
	int added = 0;
	for (auto& up : dir->children) {
		Node* c = up.get();
		if (c->kind == Kind::Folder) {
			bool nameHit = !showAll && MatchName(*c, terms);
			HTREEITEM h = InsertNode(parent, c);
			int cnt = AddChildren(h, c, terms, showAll || nameHit, selItem);
			if (!showAll && !nameHit && cnt == 0) {
				TreeView_DeleteItem(g_tree, h);
				continue;
			}
			if (g_filtering || g_collapsed.find(c->rel) == g_collapsed.end()) {
				TreeView_Expand(g_tree, h, TVE_EXPAND);
			}
			if (c->rel == g_selectedRel) *selItem = h;
			added++;
		} else {
			if (!showAll && !MatchFile(*c, terms)) continue;
			HTREEITEM h = InsertNode(parent, c);
			if (c->rel == g_selectedRel) *selItem = h;
			added++;
		}
	}
	return added;
}

static int CountFiles(const Node& n) {
	int c = 0;
	for (auto& ch : n.children) c += ch->kind == Kind::Folder ? CountFiles(*ch) : 1;
	return c;
}

static void RebuildTree() {
	if (!g_tree) return;
	wchar_t buf[512] = {};
	GetWindowTextW(g_search, buf, 512);
	auto terms = SplitTerms(buf);
	g_filtering = !terms.empty();

	g_rebuilding = true;
	SendMessageW(g_tree, WM_SETREDRAW, FALSE, 0);
	TreeView_DeleteAllItems(g_tree);
	HTREEITEM sel = nullptr;
	int count = 0;
	if (g_rootNode) count = AddChildren(TVI_ROOT, g_rootNode.get(), terms, !g_filtering, &sel);
	if (sel) {
		TreeView_SelectItem(g_tree, sel);
		TreeView_EnsureVisible(g_tree, sel);
	}
	SendMessageW(g_tree, WM_SETREDRAW, TRUE, 0);
	if (!sel) SendMessageW(g_tree, WM_VSCROLL, SB_TOP, 0);
	InvalidateRect(g_tree, nullptr, TRUE);
	g_rebuilding = false;

	if (!g_rootNode || GetFileAttributesW(g_aliasRoot.c_str()) == INVALID_FILE_ATTRIBUTES) {
		SetStatus(L"エイリアスフォルダが見つかりません: " + g_aliasRoot, 2);
	} else if (g_filtering && count == 0) {
		SetStatus(L"一致するエイリアスはありません", 0);
	} else if (!sel) {
		SetStatus(std::to_wstring(CountFiles(*g_rootNode)) + L" 個のエイリアス  (ダブルクリックで適用)", 0);
	}
}

static void Rescan() {
	ScanAll();
	RebuildTree();
}

static Node* ItemNode(HTREEITEM h) {
	if (!h) return nullptr;
	TVITEMW it = {};
	it.mask = TVIF_PARAM;
	it.hItem = h;
	if (!TreeView_GetItem(g_tree, &it)) return nullptr;
	return (Node*)it.lParam;
}

static void ShowNodeInfo(Node* n) {
	if (!n) return;
	if (n->kind == Kind::Folder) {
		SetStatus(L"フォルダ: " + n->rel + L"  (" + std::to_wstring(CountFiles(*n)) + L" 個)", 0);
		return;
	}
	std::wstring s = n->kind == Kind::Effect ? L"[エフェクト] " : L"[オブジェクト] ";
	if (n->effects.empty()) {
		s += L"(エフェクト情報なし)";
	} else {
		for (size_t i = 0; i < n->effects.size(); i++) {
			if (i) s += L" / ";
			s += n->effects[i];
		}
	}
	SetStatus(s, 0);
}

//----------------------------------------------------------------------------------
//	エイリアスの適用
//----------------------------------------------------------------------------------
struct EffectSection {
	std::wstring name;
	std::vector<std::pair<std::wstring, std::string>> items;	// キー(UTF-16), 値(UTF-8)
};

static std::vector<EffectSection> ParseEffectFile(const std::string& utf8) {
	std::vector<EffectSection> secs;
	EffectSection* cur = nullptr;
	size_t pos = 0;
	while (pos < utf8.size()) {
		size_t e = utf8.find('\n', pos);
		if (e == std::string::npos) e = utf8.size();
		std::string line = utf8.substr(pos, e - pos);
		pos = e + 1;
		if (!line.empty() && line.back() == '\r') line.pop_back();
		std::string t = TrimA(line);
		if (t.empty()) continue;
		if (t[0] == '[') {
			secs.emplace_back();
			cur = &secs.back();
			continue;
		}
		if (!cur) continue;
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::wstring key = Trim(Utf8ToWide(line.substr(0, eq)));
		std::string val = line.substr(eq + 1);
		if (key == L"effect.name") {
			cur->name = Trim(Utf8ToWide(val));
		} else if (key.rfind(L"effect.", 0) == 0) {
			// その他の effect.* は設定項目ではないので無視
		} else {
			cur->items.emplace_back(key, val);
		}
	}
	secs.erase(std::remove_if(secs.begin(), secs.end(), [](const EffectSection& s) { return s.name.empty(); }), secs.end());
	return secs;
}

struct ApplyContext {
	Node* node = nullptr;
	std::wstring path;
	std::string utf8;
	std::vector<EffectSection> effects;
	bool fromDrop = false;
	// 結果
	bool ok = false;
	std::wstring message;
};

static int ApplyEffectsToObject(EDIT_SECTION* edit, OBJECT_HANDLE obj, const std::vector<EffectSection>& effects, std::wstring& failed) {
	int added = 0;
	for (auto& sec : effects) {
		EFFECT_HANDLE eff = edit->create_effect(obj, sec.name.c_str());
		if (!eff) {
			if (!failed.empty()) failed += L", ";
			failed += sec.name;
			continue;
		}
		for (auto& kv : sec.items) {
			edit->set_effect_item_value(eff, kv.first.c_str(), kv.second.c_str());
		}
		added++;
	}
	return added;
}

static void ProcApplyEffect(void* param, EDIT_SECTION* edit) {
	auto* ctx = (ApplyContext*)param;
	std::vector<OBJECT_HANDLE> targets;
	int num = edit->get_selected_object_num ? edit->get_selected_object_num() : 0;
	for (int i = 0; i < num; i++) {
		if (auto o = edit->get_selected_object(i)) targets.push_back(o);
	}
	if (targets.empty()) {
		if (auto o = edit->get_focus_object()) targets.push_back(o);
	}
	if (targets.empty()) {
		ctx->message = L"先にタイムラインでオブジェクトを選択してください";
		return;
	}
	std::wstring failed;
	int total = 0;
	for (auto o : targets) total += ApplyEffectsToObject(edit, o, ctx->effects, failed);
	if (total > 0) {
		ctx->ok = true;
		ctx->message = L"追加しました: " + std::wstring(PathFindFileNameW(ctx->path.c_str()));
		if (targets.size() > 1) ctx->message += L" (" + std::to_wstring(targets.size()) + L" オブジェクト)";
		if (!failed.empty()) ctx->message += L"  ※追加できなかったエフェクト: " + failed;
	} else {
		ctx->message = L"追加できませんでした (スクリプト未導入?): " + failed;
	}
}

static void ProcApplyObject(void* param, EDIT_SECTION* edit) {
	auto* ctx = (ApplyContext*)param;
	int layer = edit->info->layer;
	int frame = edit->info->frame;
	for (int l = layer; l < layer + 100; l++) {
		OBJECT_HANDLE h = edit->create_object_from_alias(ctx->utf8.c_str(), l, frame, 0);
		if (h) {
			edit->set_focus_object(h);
			ctx->ok = true;
			ctx->message = L"配置しました: " + std::wstring(PathFindFileNameW(ctx->path.c_str())) + L" (レイヤー " + std::to_wstring(l + 1) + L")";
			return;
		}
	}
	ctx->message = L"オブジェクトを配置できませんでした (エイリアスの内容が不正か、空きがありません)";
}

static bool LoadForApply(ApplyContext& ctx) {
	if (!ReadAliasUtf8(ctx.path, ctx.utf8)) {
		ctx.message = L"ファイルを読み込めません: " + ctx.path;
		return false;
	}
	LPCWSTR ext = PathFindExtensionW(ctx.path.c_str());
	if (_wcsicmp(ext, L".effect") == 0) {
		ctx.effects = ParseEffectFile(ctx.utf8);
		if (ctx.effects.empty()) {
			ctx.message = L"エフェクトが含まれていません: " + std::wstring(PathFindFileNameW(ctx.path.c_str()));
			return false;
		}
	}
	return true;
}

static void ApplyNode(Node* n) {
	if (!n || n->kind == Kind::Folder || !g_edit) return;
	ApplyContext ctx;
	ctx.node = n;
	ctx.path = n->path;
	if (!LoadForApply(ctx)) {
		SetStatus(ctx.message, 2);
		return;
	}
	bool called = g_edit->call_edit_section_param(&ctx, n->kind == Kind::Effect ? ProcApplyEffect : ProcApplyObject);
	if (!called) {
		SetStatus(L"今は編集できません (再生中・出力中など)", 2);
		return;
	}
	SetStatus(ctx.message, ctx.ok ? 1 : 2);
	Log(ctx.message.c_str());
}

// .effect をツリーからドラッグしてドロップした時 (独自ドラッグ)
// 設定ダイアログ (オブジェクト設定) へのドロップで、表示中のオブジェクトに追加する
// ※タイムライン (レイヤー編集) へのドロップでは追加しない
struct DropContext {
	ApplyContext apply;
	POINT pt = {};
};

static void ProcDropEffect(void* param, EDIT_SECTION* edit) {
	auto* dc = (DropContext*)param;
	auto& ctx = dc->apply;
	int layer = 0, frame = 0;
	if (edit->pos_to_layer_frame(dc->pt.x, dc->pt.y, &layer, &frame)) {
		ctx.message = L"タイムラインではなく設定ダイアログにドロップしてください";
		return;
	}
	OBJECT_HANDLE target = edit->get_focus_object();
	if (!target) {
		ctx.message = L"設定ダイアログにオブジェクトが表示されていません";
		return;
	}
	std::wstring failed;
	int added = ApplyEffectsToObject(edit, target, ctx.effects, failed);
	if (added > 0) {
		ctx.ok = true;
		ctx.message = L"追加しました: " + std::wstring(PathFindFileNameW(ctx.path.c_str()));
		if (!failed.empty()) ctx.message += L"  ※追加できなかったエフェクト: " + failed;
	} else {
		ctx.message = L"追加できませんでした (スクリプト未導入?): " + failed;
	}
}

// エフェクト名 → 種別 (EDIT_HANDLE::EFFECT_TYPE_XXXX)
static std::map<std::wstring, int> g_effectTypes;
static void EnsureEffectTypes() {
	if (!g_effectTypes.empty() || !g_edit || !g_edit->enum_effect_name) return;
	g_edit->enum_effect_name(&g_effectTypes, [](void* p, LPCWSTR name, int type, int) {
		if (name) (*(std::map<std::wstring, int>*)p)[name] = type;
	});
}

// 単一オブジェクトの .object からフィルタ効果だけを取り出す
// (先頭のメディア入力や標準描画などの出力は除く)
static std::vector<EffectSection> ExtractObjectFilters(const std::string& utf8) {
	EnsureEffectTypes();
	std::vector<EffectSection> all = ParseEffectFile(utf8);
	std::vector<EffectSection> out;
	for (size_t i = 0; i < all.size(); i++) {
		auto it = g_effectTypes.find(all[i].name);
		if (it != g_effectTypes.end()) {
			if (it->second != EDIT_HANDLE::EFFECT_TYPE_FILTER) continue;
		} else if (i == 0) {
			continue;	// 種別不明でも先頭はメディア入力とみなす
		} else if (all[i].name == L"標準描画" || all[i].name == L"拡張描画" || all[i].name == L"パーティクル出力" || all[i].name == L"音声再生") {
			continue;	// 種別一覧が取れない場合の保険 (標準の出力)
		}
		out.push_back(std::move(all[i]));
	}
	return out;
}

static void DropEffectAt(Node* n, POINT screen) {
	DropContext dc;
	dc.apply.node = n;
	dc.apply.path = n->path;
	dc.pt = screen;
	if (!LoadForApply(dc.apply)) {
		SetStatus(dc.apply.message, 2);
		return;
	}
	if (n->kind == Kind::Object) {
		if (n->objectCount > 1) {
			SetStatus(L"複数オブジェクトのエイリアスは設定ダイアログに追加できません", 2);
			return;
		}
		dc.apply.effects = ExtractObjectFilters(dc.apply.utf8);
		if (dc.apply.effects.empty()) {
			SetStatus(L"このエイリアスには追加できるフィルタ効果がありません", 2);
			return;
		}
	}
	if (!g_edit->call_edit_section_param(&dc, ProcDropEffect)) {
		SetStatus(L"今は編集できません (再生中・出力中など)", 2);
		return;
	}
	SetStatus(dc.apply.message, dc.apply.ok ? 1 : 2);
	Log(dc.apply.message.c_str());
}

// ドロップ先が AviUtl2 本体の画面 (内蔵ウィンドウの描画領域) か？
// 内蔵ウィンドウ (設定ダイアログ・タイムライン・プレビュー等) は aviutl2Manager ウィンドウに直接描画されている。
// プラグインのウィンドウやコントロールは子ウィンドウなので除外される。
static bool IsHostPanelAt(POINT screen) {
	HWND h = WindowFromPoint(screen);
	if (!h) return false;
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	if (pid != GetCurrentProcessId()) return false;
	wchar_t cls[64] = {};
	GetClassNameW(h, cls, 64);
	return wcscmp(cls, L"aviutl2Manager") == 0;
}

// 指定のスクリーン座標がタイムライン (レイヤー編集) 上か？
struct TimelineHit { POINT pt; bool hit; };
static bool IsOnTimeline(POINT screen) {
	if (!g_edit) return false;
	TimelineHit th = { screen, false };
	g_edit->call_edit_section_param(&th, [](void* p, EDIT_SECTION* edit) {
		auto* t = (TimelineHit*)p;
		int layer = 0, frame = 0;
		t->hit = edit->pos_to_layer_frame(t->pt.x, t->pt.y, &layer, &frame);
	});
	return th.hit;
}

// ドロップできる場所か？ (AviUtl2 の内蔵画面で、タイムライン以外)
static bool CanDropEffectAt(POINT screen) {
	return IsHostPanelAt(screen) && !IsOnTimeline(screen);
}

static Node* g_dragEffect = nullptr;
static bool g_dragMoved = false;

static void BeginEffectDrag(Node* n) {
	g_dragEffect = n;
	g_dragMoved = false;
	SetCapture(g_hwnd);
	SetCursor(LoadCursor(nullptr, IDC_NO));
	SetStatus(L"設定ダイアログにドロップするとエフェクトを追加します (右クリック / Esc でキャンセル)", 0);
}

static void EndEffectDrag(bool drop) {
	if (!g_dragEffect) return;
	Node* n = g_dragEffect;
	g_dragEffect = nullptr;
	if (GetCapture() == g_hwnd) ReleaseCapture();
	SetCursor(LoadCursor(nullptr, IDC_ARROW));
	if (!drop) {
		SetStatus(L"キャンセルしました", 0);
		return;
	}
	POINT pt;
	GetCursorPos(&pt);
	if (!IsHostPanelAt(pt)) {
		SetStatus(L"ドロップ先が設定ダイアログではありません", 2);
		return;
	}
	DropEffectAt(n, pt);
}

//----------------------------------------------------------------------------------
//	ドラッグ (シェルのデータオブジェクトを使う → AviUtl2 側は通常のファイルドロップとして受け取る)
//----------------------------------------------------------------------------------
// .object のドラッグ用ドロップソース
// AviUtl2 が受け付けない場所 (設定ダイアログ) で離した場合に、プラグイン側でフィルタを追加する
struct ObjectDropSource : IDropSource {
	LONG ref = 1;
	bool released = false;
	bool canFilterDrop = false;	// 単一オブジェクトなので設定ダイアログへのフィルタ追加ができる
	POINT last = { LONG_MIN, LONG_MIN };
	bool lastOk = false;
	STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
		if (riid == IID_IUnknown || riid == IID_IDropSource) {
			*ppv = static_cast<IDropSource*>(this);
			AddRef();
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}
	STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
	STDMETHODIMP_(ULONG) Release() override { return InterlockedDecrement(&ref); }	// スタック上で使う
	STDMETHODIMP QueryContinueDrag(BOOL escape, DWORD keys) override {
		if (escape || (keys & MK_RBUTTON)) return DRAGDROP_S_CANCEL;
		if (!(keys & MK_LBUTTON)) {
			released = true;
			return DRAGDROP_S_DROP;
		}
		return S_OK;
	}
	STDMETHODIMP GiveFeedback(DWORD effect) override {
		if (effect == DROPEFFECT_NONE && canFilterDrop) {
			POINT pt;
			GetCursorPos(&pt);
			if (pt.x != last.x || pt.y != last.y) {
				last = pt;
				lastOk = CanDropEffectAt(pt);
			}
			if (lastOk) {
				SetCursor(LoadCursor(nullptr, IDC_HAND));
				return S_OK;
			}
		}
		return DRAGDROP_S_USEDEFAULTCURSORS;
	}
};

static void BeginDragNode(Node* n) {
	if (!n || n->kind == Kind::Folder) return;
	HRESULT hrInit = OleInitialize(nullptr);
	if (FAILED(hrInit)) return;
	ObjectDropSource src;
	src.canFilterDrop = n->kind == Kind::Object && n->objectCount <= 1;
	DWORD effect = DROPEFFECT_NONE;
	bool started = false;
	IShellItem* item = nullptr;
	if (SUCCEEDED(SHCreateItemFromParsingName(n->path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
		IDataObject* data = nullptr;
		if (SUCCEEDED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) {
			started = true;
			SHDoDragDrop(g_hwnd, data, &src, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
			data->Release();
		}
		item->Release();
	}
	OleUninitialize();
	// AviUtl2 が受け取らなかった場所で離した → 設定ダイアログならフィルタを追加
	if (started && src.released && effect == DROPEFFECT_NONE && n->kind == Kind::Object) {
		POINT pt;
		GetCursorPos(&pt);
		if (IsHostPanelAt(pt)) DropEffectAt(n, pt);
	}
}

//----------------------------------------------------------------------------------
//	フォルダ監視
//----------------------------------------------------------------------------------
static DWORD WINAPI WatchProc(LPVOID) {
	HANDLE h = FindFirstChangeNotificationW(g_aliasRoot.c_str(), TRUE,
		FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
	if (h == INVALID_HANDLE_VALUE) return 0;
	HANDLE hs[2] = { g_watchStop, h };
	for (;;) {
		DWORD r = WaitForMultipleObjects(2, hs, FALSE, INFINITE);
		if (r != WAIT_OBJECT_0 + 1) break;
		if (g_hwnd) PostMessageW(g_hwnd, WM_APP_FS_CHANGED, 0, 0);
		if (!FindNextChangeNotification(h)) break;
	}
	FindCloseChangeNotification(h);
	return 0;
}

static void StartWatch() {
	if (g_watchThread) return;
	g_watchStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	g_watchThread = CreateThread(nullptr, 0, WatchProc, nullptr, 0, nullptr);
}

static void StopWatch() {
	if (!g_watchThread) return;
	SetEvent(g_watchStop);
	WaitForSingleObject(g_watchThread, 2000);
	CloseHandle(g_watchThread);
	CloseHandle(g_watchStop);
	g_watchThread = g_watchStop = nullptr;
}

//----------------------------------------------------------------------------------
//	ウィンドウ
//----------------------------------------------------------------------------------
static void Layout() {
	RECT rc;
	GetClientRect(g_hwnd, &rc);
	int m = Scale(4);
	int rowH = Scale(24);
	int statusH = Scale(24);
	int btnW2 = Scale(44);
	int checkH = Scale(20);
	int x = m, y = m;
	int searchW = std::max(10, (int)(rc.right - m * 3 - btnW2 - x));
	// 検索欄 (枠は WM_PAINT で描画。エディットは内側に配置)
	TEXTMETRICW tm = {};
	HDC dc = GetDC(g_hwnd);
	HGDIOBJ old = SelectObject(dc, g_font);
	GetTextMetricsW(dc, &tm);
	SelectObject(dc, old);
	ReleaseDC(g_hwnd, dc);
	int editH = tm.tmHeight + Scale(2);
	MoveWindow(g_search, x + Scale(6), y + (rowH - editH) / 2, searchW - Scale(12), editH, TRUE);
	MoveWindow(g_btnRefresh, x + searchW + m, y, btnW2, rowH, TRUE);
	// 検索窓の右下にチェックボックス (右寄せ)
	int checkW = std::min((int)rc.right - m * 2, Scale(260));
	MoveWindow(g_btnContent, x + searchW - checkW, y + rowH + Scale(2), checkW, checkH, TRUE);
	int treeTop = y + rowH + Scale(2) + checkH + m;
	MoveWindow(g_tree, 0, treeTop, rc.right, std::max(0, (int)rc.bottom - treeTop - statusH), TRUE);
	InvalidateRect(g_hwnd, nullptr, TRUE);
}

static void CreateFonts() {
	FONT_INFO* fi = g_config && g_config->get_font_info ? g_config->get_font_info(g_config, "Control") : nullptr;
	std::wstring face = (fi && fi->name && *fi->name) ? fi->name : L"Yu Gothic UI";
	float size = (fi && fi->size > 0) ? fi->size : 13.0f;
	LOGFONTW lf = {};
	lf.lfHeight = -(LONG)(size * g_dpi / 96.0f + 0.5f);
	lf.lfWeight = FW_NORMAL;
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = CLEARTYPE_QUALITY;
	wcsncpy_s(lf.lfFaceName, face.c_str(), _TRUNCATE);
	g_font = CreateFontIndirectW(&lf);
	lf.lfWeight = FW_BOLD;
	g_fontBold = CreateFontIndirectW(&lf);
}

static LRESULT CALLBACK SearchSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
	if (msg == WM_KEYDOWN) {
		if (wp == VK_ESCAPE) {
			SetWindowTextW(hwnd, L"");
			return 0;
		}
		if (wp == VK_DOWN || wp == VK_RETURN) {
			SetFocus(g_tree);
			if (!TreeView_GetSelection(g_tree)) {
				// 最初のファイルを選択
				HTREEITEM h = TreeView_GetRoot(g_tree);
				while (h) {
					Node* n = ItemNode(h);
					if (n && n->kind != Kind::Folder) break;
					h = TreeView_GetNextVisible(g_tree, h);
				}
				if (!h) h = TreeView_GetRoot(g_tree);
				if (h) TreeView_SelectItem(g_tree, h);
			}
			return 0;
		}
	} else if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) {
		return 0;
	}
	return DefSubclassProc(hwnd, msg, wp, lp);
}

static void DrawCheckBox(const DRAWITEMSTRUCT* di) {
	HDC dc = di->hDC;
	RECT rc = di->rcItem;
	FillRect(dc, &rc, g_brBk);
	int box = Scale(13);
	RECT b = { rc.right - box - Scale(2), rc.top + (rc.bottom - rc.top - box) / 2, 0, 0 };
	b.right = b.left + box;
	b.bottom = b.top + box;
	// 文字 (チェックボックスの左側、右寄せ)
	wchar_t text[128];
	GetWindowTextW(di->hwndItem, text, 128);
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, g_contentSearch ? g_colText : g_colTextDim);
	HGDIOBJ old = SelectObject(dc, g_font);
	RECT tr = { rc.left, rc.top, b.left - Scale(5), rc.bottom };
	DrawTextW(dc, text, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
	SelectObject(dc, old);
	// 箱
	HBRUSH fill = CreateSolidBrush(g_contentSearch ? g_colBtnOn : g_colEditBk);
	FillRect(dc, &b, fill);
	DeleteObject(fill);
	HPEN pen = CreatePen(PS_SOLID, 1, g_colTextDim);
	HGDIOBJ op = SelectObject(dc, pen);
	HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
	Rectangle(dc, b.left, b.top, b.right, b.bottom);
	SelectObject(dc, ob);
	SelectObject(dc, op);
	DeleteObject(pen);
	if (g_contentSearch) {
		HPEN cp = CreatePen(PS_SOLID, std::max(2, Scale(2)), g_colText);
		op = SelectObject(dc, cp);
		POINT pts[3] = {
			{ b.left + box * 22 / 100, b.top + box * 52 / 100 },
			{ b.left + box * 42 / 100, b.top + box * 72 / 100 },
			{ b.left + box * 78 / 100, b.top + box * 28 / 100 },
		};
		Polyline(dc, pts, 3);
		SelectObject(dc, op);
		DeleteObject(cp);
	}
	if (di->itemState & ODS_FOCUS) DrawFocusRect(dc, &tr);
}

static void DrawButton(const DRAWITEMSTRUCT* di) {
	if (di->CtlID == IDC_BTN_CONTENT) {
		DrawCheckBox(di);
		return;
	}
	bool on = false;
	bool pressed = (di->itemState & ODS_SELECTED) != 0;
	COLORREF bg = on ? g_colBtnOn : g_colBtn;
	if (pressed) bg = StyleColor("ButtonBodyPress", RGB(0xa0, 0xa0, 0xa0));
	HBRUSH br = CreateSolidBrush(bg);
	FillRect(di->hDC, &di->rcItem, br);
	DeleteObject(br);
	wchar_t text[64];
	GetWindowTextW(di->hwndItem, text, 64);
	SetBkMode(di->hDC, TRANSPARENT);
	SetTextColor(di->hDC, g_colText);
	HGDIOBJ old = SelectObject(di->hDC, g_font);
	RECT r = di->rcItem;
	DrawTextW(di->hDC, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	SelectObject(di->hDC, old);
}

static LRESULT OnTreeCustomDraw(NMTVCUSTOMDRAW* cd) {
	switch (cd->nmcd.dwDrawStage) {
		case CDDS_PREPAINT:
			return CDRF_NOTIFYITEMDRAW;
		case CDDS_ITEMPREPAINT: {
			Node* n = (Node*)cd->nmcd.lItemlParam;
			if (!n) return CDRF_DODEFAULT;
			switch (n->kind) {
				case Kind::Folder: cd->clrText = g_colFolder; break;
				case Kind::Object: cd->clrText = g_colObject; break;
				case Kind::Effect: cd->clrText = g_colEffect; break;
			}
			if (n->kind == Kind::Folder) {
				SelectObject(cd->nmcd.hdc, g_fontBold);
				return CDRF_NEWFONT;
			}
			return CDRF_DODEFAULT;
		}
	}
	return CDRF_DODEFAULT;
}

static void ShowContextMenu(HTREEITEM h, POINT screen) {
	Node* n = ItemNode(h);
	HMENU m = CreatePopupMenu();
	if (n && n->kind != Kind::Folder) {
		AppendMenuW(m, MF_STRING, IDM_APPLY, n->kind == Kind::Effect ? L"選択中のオブジェクトに追加(&A)" : L"タイムラインに配置(&A)");
		AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
		AppendMenuW(m, MF_STRING, IDM_SHOW_IN_EXPLORER, L"エクスプローラーで表示(&E)");
		AppendMenuW(m, MF_STRING, IDM_OPEN_TEXT, L"テキストエディタで開く(&T)");
		AppendMenuW(m, MF_STRING, IDM_COPY_PATH, L"パスをコピー(&C)");
	} else if (n) {
		AppendMenuW(m, MF_STRING, IDM_OPEN_FOLDER, L"フォルダを開く(&O)");
		AppendMenuW(m, MF_STRING, IDM_COPY_PATH, L"パスをコピー(&C)");
	}
	if (n) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(m, MF_STRING, IDM_EXPAND_ALL, L"すべて展開");
	AppendMenuW(m, MF_STRING, IDM_COLLAPSE_ALL, L"すべて折りたたむ");
	AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(m, MF_STRING, IDM_OPEN_ROOT, L"Alias フォルダを開く");
	AppendMenuW(m, MF_STRING, IDM_RELOAD, L"再読み込み(&R)");
	int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, g_hwnd, nullptr);
	DestroyMenu(m);
	switch (cmd) {
		case IDM_APPLY: ApplyNode(n); break;
		case IDM_SHOW_IN_EXPLORER:
			if (n) {
				std::wstring args = L"/select,\"" + n->path + L"\"";
				ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
			}
			break;
		case IDM_OPEN_TEXT:
			if (n) ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + n->path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
			break;
		case IDM_OPEN_FOLDER:
			if (n) ShellExecuteW(nullptr, L"open", n->path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			break;
		case IDM_OPEN_ROOT:
			ShellExecuteW(nullptr, L"open", g_aliasRoot.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			break;
		case IDM_COPY_PATH:
			if (n && OpenClipboard(g_hwnd)) {
				EmptyClipboard();
				size_t bytes = (n->path.size() + 1) * sizeof(wchar_t);
				HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
				if (g) {
					memcpy(GlobalLock(g), n->path.c_str(), bytes);
					GlobalUnlock(g);
					SetClipboardData(CF_UNICODETEXT, g);
				}
				CloseClipboard();
			}
			break;
		case IDM_EXPAND_ALL:
		case IDM_COLLAPSE_ALL: {
			bool expand = cmd == IDM_EXPAND_ALL;
			std::vector<Node*> stack;
			if (g_rootNode) stack.push_back(g_rootNode.get());
			while (!stack.empty()) {
				Node* d = stack.back();
				stack.pop_back();
				for (auto& c : d->children) {
					if (c->kind != Kind::Folder) continue;
					if (expand) g_collapsed.erase(c->rel);
					else g_collapsed.insert(c->rel);
					stack.push_back(c.get());
				}
			}
			SaveCollapsed();
			RebuildTree();
			break;
		}
		case IDM_RELOAD: Rescan(); break;
	}
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	switch (msg) {
		case WM_CREATE: {
			g_hwnd = hwnd;
			g_search = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
				0, 0, 10, 10, hwnd, (HMENU)IDC_SEARCH, g_hinst, nullptr);
			SendMessageW(g_search, WM_SETFONT, (WPARAM)g_font, FALSE);
			SendMessageW(g_search, EM_SETCUEBANNER, TRUE, (LPARAM)L"検索 (スペース区切りで AND)");
			SetWindowSubclass(g_search, SearchSubclass, 1, 0);

			g_btnContent = CreateWindowExW(0, WC_BUTTONW, L"エイリアスに含まれるフィルタも検索する", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
				0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_CONTENT, g_hinst, nullptr);
			g_btnRefresh = CreateWindowExW(0, WC_BUTTONW, L"更新", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
				0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_REFRESH, g_hinst, nullptr);

			g_tree = CreateWindowExW(0, WC_TREEVIEWW, L"",
				WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASLINES | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_INFOTIP,
				0, 0, 10, 10, hwnd, (HMENU)IDC_TREE, g_hinst, nullptr);
			SetWindowTheme(g_tree, L"DarkMode_Explorer", nullptr);
			TreeView_SetExtendedStyle(g_tree, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
			SendMessageW(g_tree, WM_SETFONT, (WPARAM)g_font, FALSE);
			TreeView_SetBkColor(g_tree, g_colBk);
			TreeView_SetTextColor(g_tree, g_colText);
			TreeView_SetLineColor(g_tree, g_colTextDim);
			TreeView_SetIndent(g_tree, Scale(18));
			TreeView_SetItemHeight(g_tree, Scale(22));
			if (HWND tip = TreeView_GetToolTips(g_tree)) {
				SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, Scale(480));
				SendMessageW(tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
			}
			Rescan();
			StartWatch();
			return 0;
		}
		case WM_SIZE:
			Layout();
			return 0;
		case WM_ERASEBKGND: {
			RECT rc;
			GetClientRect(hwnd, &rc);
			FillRect((HDC)wp, &rc, g_brBk);
			return 1;
		}
		case WM_PAINT: {
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			RECT rc;
			GetClientRect(hwnd, &rc);
			// 検索欄の背景
			RECT sr;
			GetWindowRect(g_search, &sr);
			MapWindowPoints(nullptr, hwnd, (POINT*)&sr, 2);
			RECT box = { Scale(4), Scale(4), sr.right + Scale(6), Scale(4) + Scale(24) };
			HBRUSH br = CreateSolidBrush(g_colEditBk);
			FillRect(dc, &box, br);
			DeleteObject(br);
			// ステータス行
			RECT st = { Scale(6), rc.bottom - Scale(24), rc.right - Scale(6), rc.bottom };
			SetBkMode(dc, TRANSPARENT);
			COLORREF c = g_colTextDim;
			if (g_statusKind == 1) c = g_colOk;
			if (g_statusKind == 2) c = g_colError;
			SetTextColor(dc, c);
			HGDIOBJ old = SelectObject(dc, g_font);
			DrawTextW(dc, g_status.c_str(), -1, &st, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
			SelectObject(dc, old);
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_CTLCOLOREDIT:
			SetTextColor((HDC)wp, g_colText);
			SetBkColor((HDC)wp, g_colEditBk);
			return (LRESULT)g_brEdit;
		case WM_DRAWITEM:
			DrawButton((DRAWITEMSTRUCT*)lp);
			return TRUE;
		case WM_COMMAND:
			switch (LOWORD(wp)) {
				case IDC_SEARCH:
					if (HIWORD(wp) == EN_CHANGE) SetTimer(hwnd, ID_TIMER_SEARCH, 150, nullptr);
					return 0;
				case IDC_BTN_CONTENT:
					g_contentSearch = !g_contentSearch;
					IniSet(L"ContentSearch", g_contentSearch ? L"1" : L"0");
					InvalidateRect(g_btnContent, nullptr, TRUE);
					RebuildTree();
					SetStatus(g_contentSearch ? L"エイリアスに含まれるフィルタ名・スクリプト名・設定値も検索します" : L"ファイル名・フォルダ名だけを検索します", 0);
					return 0;
				case IDC_BTN_REFRESH:
					Rescan();
					return 0;
			}
			break;
		case WM_TIMER:
			KillTimer(hwnd, wp);
			if (wp == ID_TIMER_SEARCH) RebuildTree();
			else if (wp == ID_TIMER_RESCAN) Rescan();
			return 0;
		case WM_APP_FS_CHANGED:
			SetTimer(hwnd, ID_TIMER_RESCAN, 500, nullptr);
			return 0;
		case WM_NOTIFY: {
			auto* nh = (NMHDR*)lp;
			if (nh->idFrom != IDC_TREE) break;
			switch (nh->code) {
				case NM_CUSTOMDRAW:
					return OnTreeCustomDraw((NMTVCUSTOMDRAW*)lp);
				case NM_DBLCLK: {
					TVHITTESTINFO ht = {};
					GetCursorPos(&ht.pt);
					ScreenToClient(g_tree, &ht.pt);
					HTREEITEM h = TreeView_HitTest(g_tree, &ht);
					if (h && (ht.flags & TVHT_ONITEM)) {
						Node* n = ItemNode(h);
						if (n && n->kind != Kind::Folder) {
							ApplyNode(n);
							return TRUE;
						}
					}
					return 0;
				}
				case NM_RCLICK: {
					TVHITTESTINFO ht = {};
					GetCursorPos(&ht.pt);
					POINT screen = ht.pt;
					ScreenToClient(g_tree, &ht.pt);
					HTREEITEM h = TreeView_HitTest(g_tree, &ht);
					if (h) TreeView_SelectItem(g_tree, h);
					ShowContextMenu(h, screen);
					return TRUE;
				}
				case TVN_KEYDOWN: {
					auto* kd = (NMTVKEYDOWN*)lp;
					if (kd->wVKey == VK_RETURN) {
						ApplyNode(ItemNode(TreeView_GetSelection(g_tree)));
						return TRUE;
					}
					if (kd->wVKey == VK_F5) {
						Rescan();
						return TRUE;
					}
					return 0;
				}
				case TVN_SELCHANGEDW: {
					auto* nv = (NMTREEVIEWW*)lp;
					Node* n = (Node*)nv->itemNew.lParam;
					if (!g_rebuilding && n) {
						g_selectedRel = n->rel;
						ShowNodeInfo(n);
					}
					return 0;
				}
				case TVN_ITEMEXPANDEDW: {
					auto* nv = (NMTREEVIEWW*)lp;
					if (g_rebuilding || g_filtering) return 0;
					Node* n = (Node*)nv->itemNew.lParam;
					if (!n) return 0;
					if (nv->action & TVE_EXPAND) g_collapsed.erase(n->rel);
					else if (nv->action & TVE_COLLAPSE) g_collapsed.insert(n->rel);
					SaveCollapsed();
					return 0;
				}
				case TVN_BEGINDRAGW: {
					auto* nv = (NMTREEVIEWW*)lp;
					Node* n = (Node*)nv->itemNew.lParam;
					TreeView_SelectItem(g_tree, nv->itemNew.hItem);
					if (n && n->kind == Kind::Effect) BeginEffectDrag(n);	// .effect は設定ダイアログへ (独自ドラッグ)
					else BeginDragNode(n);									// .object はタイムラインへ (OLE ドラッグ)
					return 0;
				}
				case TVN_GETINFOTIPW: {
					auto* gt = (NMTVGETINFOTIPW*)lp;
					Node* n = (Node*)gt->lParam;
					if (!n) return 0;
					std::wstring s = n->rel;
					if (n->kind != Kind::Folder) {
						s += n->kind == Kind::Effect ? L"\n[エフェクト]" : L"\n[オブジェクト]";
						if (n->objectCount > 1) s += L"  " + std::to_wstring(n->objectCount) + L" 個のオブジェクト";
						for (auto& e : n->effects) s += L"\n  ・" + e;
					}
					wcsncpy_s(gt->pszText, gt->cchTextMax, s.c_str(), _TRUNCATE);
					return 0;
				}
			}
			break;
		}
		case WM_MOUSEMOVE:
			if (g_dragEffect) {
				POINT pt;
				GetCursorPos(&pt);
				static POINT last = { LONG_MIN, LONG_MIN };
				static bool lastOk = false;
				if (pt.x != last.x || pt.y != last.y) {
					last = pt;
					lastOk = CanDropEffectAt(pt);
				}
				SetCursor(LoadCursor(nullptr, lastOk ? IDC_HAND : IDC_NO));
				return 0;
			}
			break;
		case WM_LBUTTONUP:
			if (g_dragEffect) {
				EndEffectDrag(true);
				return 0;
			}
			break;
		case WM_RBUTTONDOWN:
			if (g_dragEffect) {
				EndEffectDrag(false);
				return 0;
			}
			break;
		case WM_KEYDOWN:
			if (g_dragEffect && wp == VK_ESCAPE) {
				EndEffectDrag(false);
				return 0;
			}
			break;
		case WM_CAPTURECHANGED:
			if (g_dragEffect && (HWND)lp != g_hwnd) {
				g_dragEffect = nullptr;
				SetStatus(L"キャンセルしました", 0);
			}
			break;
		case WM_DESTROY:
			StopWatch();
			g_hwnd = nullptr;
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

//----------------------------------------------------------------------------------
//	プラグイン定義
//----------------------------------------------------------------------------------
static COMMON_PLUGIN_TABLE common_plugin_table = {
	PLUGIN_NAME,
	PLUGIN_NAME L" version " PLUGIN_VERSION,
};

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		g_hinst = hModule;
		DisableThreadLibraryCalls(hModule);
	}
	return TRUE;
}

EXTERN_C __declspec(dllexport) DWORD RequiredVersion() {
	return 2003300;
}

EXTERN_C __declspec(dllexport) void InitializeLogger(LOG_HANDLE* handle) {
	g_log = handle;
}

EXTERN_C __declspec(dllexport) void InitializeConfig(CONFIG_HANDLE* handle) {
	g_config = handle;
}

EXTERN_C __declspec(dllexport) bool InitializePlugin(DWORD) {
	return true;
}

EXTERN_C __declspec(dllexport) void UninitializePlugin() {
	StopWatch();
	if (g_hwnd) DestroyWindow(g_hwnd);
	if (g_font) DeleteObject(g_font);
	if (g_fontBold) DeleteObject(g_fontBold);
	if (g_brBk) DeleteObject(g_brBk);
	if (g_brEdit) DeleteObject(g_brEdit);
	g_font = g_fontBold = nullptr;
	g_brBk = g_brEdit = nullptr;
}

EXTERN_C __declspec(dllexport) COMMON_PLUGIN_TABLE* GetCommonPluginTable(void) {
	return &common_plugin_table;
}

EXTERN_C __declspec(dllexport) void RegisterPlugin(HOST_APP_TABLE* host) {
	// パス
	wchar_t modPath[MAX_PATH * 2] = {};
	GetModuleFileNameW(g_hinst, modPath, (DWORD)std::size(modPath));
	g_iniPath = modPath;
	size_t dot = g_iniPath.find_last_of(L'.');
	if (dot != std::wstring::npos) g_iniPath.erase(dot);
	g_iniPath += L".ini";
	if (g_config && g_config->app_data_path && *g_config->app_data_path) {
		g_aliasRoot = std::wstring(g_config->app_data_path);
		if (!g_aliasRoot.empty() && g_aliasRoot.back() == L'\\') g_aliasRoot.pop_back();
		g_aliasRoot += L"\\Alias";
	} else {
		wchar_t pd[MAX_PATH] = {};
		GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
		g_aliasRoot = std::wstring(pd) + L"\\aviutl2\\Alias";
	}
	LoadSettings();

	// 色・フォント
	g_dpi = GetDpiForSystem();
	g_colBk = StyleColor("Background", RGB(0x20, 0x20, 0x20));
	g_colText = StyleColor("Text", RGB(0xff, 0xff, 0xff));
	g_colTextDim = StyleColor("TextDisable", RGB(0x90, 0x90, 0x90));
	g_colEditBk = StyleColor("Grouping", RGB(0x38, 0x38, 0x38));
	g_colBtn = StyleColor("ButtonBody", RGB(0x60, 0x60, 0x60));
	g_colBtnOn = StyleColor("ButtonBodySelect", RGB(0x70, 0x70, 0xc0));
	g_colBorder = StyleColor("WindowBorder", RGB(0x58, 0x58, 0x58));
	g_colFolder = g_colText;
	g_colError = RGB(0xff, 0x80, 0x80);
	g_colOk = RGB(0x90, 0xe0, 0x90);
	g_brBk = CreateSolidBrush(g_colBk);
	g_brEdit = CreateSolidBrush(g_colEditBk);
	CreateFonts();

	INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES };
	InitCommonControlsEx(&icc);

	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpszClassName = WINDOW_CLASS;
	wc.lpfnWndProc = WndProc;
	wc.hInstance = g_hinst;
	wc.hbrBackground = g_brBk;
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	if (!RegisterClassExW(&wc)) return;

	HWND hwnd = CreateWindowExW(0, WINDOW_CLASS, PLUGIN_NAME, WS_POPUP | WS_CLIPCHILDREN,
		CW_USEDEFAULT, CW_USEDEFAULT, 300, 500, nullptr, nullptr, g_hinst, nullptr);
	if (!hwnd) return;

	host->register_window_client(PLUGIN_NAME, hwnd);
	g_edit = host->create_edit_handle();
}
