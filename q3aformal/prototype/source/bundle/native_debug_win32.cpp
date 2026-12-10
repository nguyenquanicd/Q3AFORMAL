
#include "native_debug_win32.hpp"
#include "verify_bundle.hpp"
#include "debug_session_state.hpp"
#include "windows_file_path.hpp"
#include "q3a_build_info.hpp"
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <system_error>

#include <algorithm>
#include <iomanip>
#include <array>
#include <fstream>
#include <ostream>
#include <sstream>
#include <type_traits>
#include <limits>
#include <cwctype>
#include <cwchar>
#include <commctrl.h>
#include <iostream>
#include <memory>
#include <objbase.h>
#include <stdexcept>
#include <utility>
#include <windowsx.h>

namespace q3a::debug {
namespace {

constexpr wchar_t window_class[] = L"Q3AFormalNativeDebug";
constexpr wchar_t about_window_class[] = L"Q3AFormalNativeAbout";
constexpr wchar_t github_repository[] = L"https://github.com/nguyenquanicd/Q3AFORMAL";
enum Button : int { Previous = 101, Next, Witness, ZoomIn, ZoomOut, SignalList, OpenSession, SaveSession, ShowSignal, PreviousChange, NextChange, Radix, ToggleMarker, GoToMarker, SignalSearch, GroupName, SaveGroup, UseGroup, OpenBundle, OpenProject, FullscreenButton, ProjectTree };
enum MenuCommand : int { ToggleFullscreen = 301, ExitFullscreen, ShowAbout };
constexpr int about_github_link = 401;
constexpr int about_close = 402;

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const auto count = static_cast<int>(text.size());
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        throw std::runtime_error("debug text is too large");
    const auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), count, nullptr, 0);
    if (size <= 0) throw std::runtime_error("invalid UTF-8 debug text");
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), count, result.data(), size) != size)
        throw std::runtime_error("cannot decode debug text");
    return result;
}


std::string read_session_file(const std::filesystem::path& path) {
    const auto target = bundle::detail::windows_file_path(std::filesystem::absolute(path));
    const auto opened = CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (opened == INVALID_HANDLE_VALUE)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "cannot open the saved debug session");
    const std::unique_ptr<void, decltype(&CloseHandle)> handle(opened, &CloseHandle);
    LARGE_INTEGER bytes{};
    if (!GetFileSizeEx(handle.get(), &bytes) || bytes.QuadPart < 0 || bytes.QuadPart > 4 * 1024 * 1024)
        throw std::runtime_error("invalid debug session file size");
    std::string data(static_cast<std::size_t>(bytes.QuadPart), '\0');
    DWORD count{};
    if (!data.empty() && (!ReadFile(handle.get(), data.data(), static_cast<DWORD>(data.size()), &count, nullptr) ||
                          count != data.size())) {
        throw std::runtime_error("cannot read the saved debug session");
    }
    return data;
}

void write_session_file(const std::filesystem::path& path, const bundle::VerifiedDebugSession& session,
                        const bundle::DebugSessionState& state) {
    const auto data = bundle::encode_debug_session(session, state);
    const auto target = bundle::detail::windows_file_path(std::filesystem::absolute(path));
    const bool replacing = std::filesystem::exists(target);
    if (replacing) (void)bundle::decode_debug_session(session, read_session_file(path));
    auto stage = target;
    stage += L".q3a-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto handle = CreateFileW(stage.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create the staged debug session");
    const auto size = static_cast<DWORD>(data.size());
    DWORD written{};
    const bool complete = WriteFile(handle, data.data(), size, &written, nullptr) && written == size &&
        FlushFileBuffers(handle);
    const bool closed = CloseHandle(handle) != 0;
    const auto flags = MOVEFILE_WRITE_THROUGH | (replacing ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!complete || !closed || !MoveFileExW(stage.c_str(), target.c_str(), flags)) {
        DeleteFileW(stage.c_str());
        throw std::runtime_error("cannot publish the saved debug session");
    }
}

std::optional<std::filesystem::path> session_path(HWND owner, bool save) {
    std::wstring path(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = L"Q3A debug session (*.json)\0*.json\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
        (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))) {
        if (CommDlgExtendedError()) throw std::runtime_error("Windows could not select the debug session file");
        return std::nullopt;
    }
    return std::filesystem::path(path.c_str());
}

std::optional<std::filesystem::path> pick_directory(HWND owner, const wchar_t* title) {
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        throw std::runtime_error("cannot initialize the Windows folder picker");
    struct ApartmentCleanup {
        HRESULT result;
        ~ApartmentCleanup() { if (SUCCEEDED(result)) CoUninitialize(); }
    } cleanup{apartment};

    BROWSEINFOW dialog{};
    dialog.hwndOwner = owner;
    dialog.lpszTitle = title;
    dialog.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    const auto item = SHBrowseForFolderW(&dialog);
    if (!item) return std::nullopt;
    std::unique_ptr<ITEMIDLIST, decltype(&CoTaskMemFree)> item_owner(item, &CoTaskMemFree);
    std::wstring path(32768, L'\0');
    if (!SHGetPathFromIDListW(item_owner.get(), path.data()))
        throw std::runtime_error("cannot resolve the selected folder");
    path.resize(std::wcslen(path.c_str()));
    return std::filesystem::path(path);
}


std::wstring control_text(HWND control) {
    const auto len = GetWindowTextLengthW(control);
    std::wstring result(static_cast<std::size_t>(len) + 1, L'\0');
    const auto copied = GetWindowTextW(control, result.data(), len + 1);
    result.resize(static_cast<std::size_t>(copied));
    return result;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const auto count = static_cast<int>(text.size());
    const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), count, nullptr, 0, nullptr, nullptr);
    if (size <= 0) throw std::runtime_error("invalid Unicode group name");
    std::string result(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), count, result.data(), size, nullptr, nullptr) != size)
        throw std::runtime_error("cannot encode group name");
    return result;
}

struct AboutDialogState {
    std::wstring description;
};

LRESULT CALLBACK about_message(HWND handle, UINT message, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<AboutDialogState*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lp);
        state = static_cast<AboutDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    switch (message) {
    case WM_CREATE: {
        const auto description = CreateWindowExW(0, L"STATIC", state->description.c_str(),
            WS_CHILD | WS_VISIBLE | SS_LEFT, 22, 18, 586, 260, handle, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        const auto link = CreateWindowExW(0, L"BUTTON", github_repository,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 22, 292, 470, 26, handle,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(about_github_link)),
            GetModuleHandleW(nullptr), nullptr);
        const auto close = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 514, 292, 94, 28, handle,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(about_close)),
            GetModuleHandleW(nullptr), nullptr);
        if (!description || !link || !close) return -1;
        const auto font = reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT));
        SendMessageW(description, WM_SETFONT, font, FALSE);
        SendMessageW(link, WM_SETFONT, font, FALSE);
        SendMessageW(close, WM_SETFONT, font, FALSE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == about_github_link && HIWORD(wp) == BN_CLICKED) {
            const auto opened = reinterpret_cast<INT_PTR>(ShellExecuteW(
                handle, L"open", github_repository, nullptr, nullptr, SW_SHOWNORMAL));
            if (opened <= 32)
                MessageBoxW(handle, L"Windows could not open the Q3AFORMAL GitHub repository.",
                    L"About Q3AFORMAL", MB_OK | MB_ICONERROR);
            return 0;
        }
        if (LOWORD(wp) == about_close || LOWORD(wp) == IDCANCEL) {
            DestroyWindow(handle);
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            DestroyWindow(handle);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(handle);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
        break;
    default:
        break;
    }
    return DefWindowProcW(handle, message, wp, lp);
}

void show_about_dialog(HWND owner) {
    WNDCLASSW kind{};
    kind.lpfnWndProc = about_message;
    kind.hInstance = GetModuleHandleW(nullptr);
    kind.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    kind.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    kind.lpszClassName = about_window_class;
    if (!RegisterClassW(&kind) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("cannot register the Q3AFORMAL About window");

    std::wstring build_id;
    for (const char* digit = q3a::build_info::kBuildId; *digit; ++digit)
        build_id.push_back(static_cast<wchar_t>(*digit));
    AboutDialogState state;
    state.description = L"Q3AFORMAL\r\n"
        L"Independent formal verification software for ASIC RTL.\r\n\r\n"
        L"Origin\r\n"
        L"Q3AFORMAL is an independently developed project for source-based RTL formal verification. "
        L"Its repository contains the RTL frontend, proof engines, trace replay, and proof checker. "
        L"It is not an official product of a commercial EDA vendor.\r\n\r\n"
        L"Version\r\n"
        L"Development build (R17 Preview source line)\r\nBuild ID: " + build_id + L"\r\n\r\n"
        L"Authors / Tác giả\r\nNguyễn Đắc Tâm và Nguyễn Quân";

    RECT owner_bounds{};
    if (!owner || !GetWindowRect(owner, &owner_bounds))
        throw std::runtime_error("cannot locate the native debug window for About");
    const int x = owner_bounds.left + ((owner_bounds.right - owner_bounds.left) - 640) / 2;
    const int y = owner_bounds.top + ((owner_bounds.bottom - owner_bounds.top) - 370) / 2;
    EnableWindow(owner, FALSE);
    const auto dialog = CreateWindowExW(WS_EX_DLGMODALFRAME, about_window_class,
        L"About Q3AFORMAL", WS_POPUP | WS_CAPTION | WS_SYSMENU,
        x, y, 640, 370, owner, nullptr, GetModuleHandleW(nullptr), &state);
    if (!dialog) {
        EnableWindow(owner, TRUE);
        throw std::runtime_error("cannot create the Q3AFORMAL About window");
    }
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    MSG incoming{};
    BOOL status = 1;
    while (IsWindow(dialog) && (status = GetMessageW(&incoming, nullptr, 0, 0)) > 0) {
        if (!IsDialogMessageW(dialog, &incoming)) {
            TranslateMessage(&incoming);
            DispatchMessageW(&incoming);
        }
    }
    if (status == 0) PostQuitMessage(static_cast<int>(incoming.wParam));
    if (IsWindow(dialog)) DestroyWindow(dialog);
    EnableWindow(owner, TRUE);
    SetActiveWindow(owner);
    if (status < 0) throw std::runtime_error("the About window message loop failed");
}

constexpr COLORREF purple_ink = RGB(41, 24, 69);
constexpr COLORREF purple_accent = RGB(78, 32, 150);
constexpr COLORREF purple_panel = RGB(249, 245, 255);
constexpr COLORREF purple_divider = RGB(193, 170, 230);
constexpr int toolbar_columns = 8;
constexpr int content_top = 116;
enum class Splitter { None, Columns, Workspace, Project, Run };

#include "native_project_tree_win32.inc"

struct Window {
    Window() = default;
    explicit Window(const bundle::VerifiedDebugSession& input, std::uint64_t initial_span = 32)
        : span(initial_span) { attach_session(input); }

    const bundle::VerifiedDebugSession* session = nullptr;
    std::unique_ptr<bundle::VerifiedDebugSession> owned_session;
    std::vector<std::string> selected;
    WaveViewport viewport{};
    bundle::DebugSessionState retained;
    frontend::SourceLocation active_source;
    std::filesystem::path test_path;
    std::filesystem::path test_bundle_path;
    std::uint64_t span = 32;
    RECT plot{};
    HWND run{};
    HWND run_label{};
    HWND signal_label{};
    HWND project_label{};
    HWND wave_label{};
    ProjectTreeView project;
    HBITMAP logo = nullptr;
    HBRUSH surface = CreateSolidBrush(purple_panel);
    bool project_preview = false;
    HWND signals{};
    HWND search{};
    HWND group_name{};
    HWND save_group{};
    HWND use_group{};
    std::vector<std::size_t> signal_rows;
    HWND source{};
    HWND location{};
    std::vector<HWND> buttons;
    HMENU menu_bar{};
    HMENU view_menu{};
    std::wstring failure;
    bool closed = false;
    ~Window() {
        if (logo) DeleteObject(logo);
        if (surface) DeleteObject(surface);
    }
    double left_pane_ratio = 0.25;
    double project_split_ratio = 0.34;
    double run_split_ratio = 0.76;
    double horizontal_split_ratio = 2.0 / 3.0;
    RECT vertical_splitter{};
    RECT horizontal_splitter{};
    RECT project_splitter{};
    RECT run_splitter{};
    Splitter dragging = Splitter::None;
    bool fullscreen = false;
    LONG_PTR windowed_style{};
    LONG_PTR windowed_ex_style{};
    WINDOWPLACEMENT windowed_placement{};

    struct WindowCacheEntry {
        std::vector<std::string> selection;
        WaveViewport view;
    };
    std::vector<WindowCacheEntry> window_cache;
    std::size_t uncached_windows = 0;
    std::size_t completed_paints = 0;

    bool loaded() const { return session != nullptr; }

    void attach_session(const bundle::VerifiedDebugSession& input) {
        if (input.frame_count == 0 || input.view.selected.empty())
            throw std::invalid_argument("no validated waveform");
        session = &input;
        selected = input.view.selected;
        retained = {};
        retained.groups = input.view.groups;
        window_cache.clear();
        uncached_windows = 0;
        jump_to_witness();
        if (run) {
            update_run_panel();
            update_signal_list();
            update_group_list();
            project.show_archive(input);
            show_source(input.view.assertion);
            update_loaded_controls();
            InvalidateRect(GetParent(run), nullptr, TRUE);
        }
    }

    void load_bundle(const std::filesystem::path& directory) {
        auto staged = std::make_unique<bundle::VerifiedDebugSession>(
            bundle::open_verified_debug_session(directory, {}));
        if (staged->frame_count == 0 || staged->view.selected.empty())
            throw std::invalid_argument("selected bundle contains no validated waveform");
        span = 32;
        owned_session = std::move(staged);
        attach_session(*owned_session);
        failure.clear();
    }

    WaveViewport window_for(std::uint64_t first, std::uint64_t last, std::uint64_t cursor,
                            const std::vector<std::string>& selection) {
        const auto existing = std::find_if(window_cache.begin(), window_cache.end(), [&](const auto& entry) {
            return entry.view.first == first && entry.view.last == last && entry.selection == selection;
        });
        if (existing != window_cache.end()) {
            std::rotate(existing, existing + 1, window_cache.end());
            auto wave = window_cache.back().view;
            wave.cursor = cursor;
            return wave;
        }
        auto wave = read_verified_viewport(*session, first, last, cursor, selection);
        constexpr std::size_t max_cache_entries = 4;
        if (window_cache.size() == max_cache_entries) window_cache.erase(window_cache.begin());
        window_cache.push_back({selection, wave});
        ++uncached_windows;
        return wave;
    }

    void read(std::uint64_t first, std::uint64_t cursor) {
        auto count = std::min(span, session->frame_count);
        first = std::min(first, session->frame_count - count);
        const auto last = first + count - 1;
        viewport = window_for(first, last, cursor, selected);
        viewport.radix = retained.radix == "Binary" ? 2 : retained.radix == "Unsigned" ? 10 : 16;
        viewport.markers = retained.markers;
        if (session->describe_cursor) update_run_panel();
    }

    void jump_to_witness() {
        const auto frame = session->candidate_frame;
        read(frame > span / 2 ? frame - span / 2 : 0, frame);
    }

    void show_source(const frontend::SourceLocation& at) {
        project_preview = false;
        active_source = at;
        auto title = widen(at.file) + L":" + std::to_wstring(at.line);
        SetWindowTextW(location, title.c_str());
        const auto found = session->view.sources.find(at.file);
        if (found != session->view.sources.end()) {
            set_project_text(source, found->second);
        } else if (session->read_project_file &&
                   std::binary_search(session->project_files.begin(), session->project_files.end(), "rtl/" + at.file)) {
            set_project_text(source, session->read_project_file("rtl/" + at.file));
        } else {
            SetWindowTextW(source, L"Source text unavailable in this bundle.");
            return;
        }
        if (at.line == 0 || at.line > static_cast<std::size_t>(std::numeric_limits<int>::max())) return;
        const auto start = SendMessageW(source, EM_LINEINDEX, at.line - 1, 0);
        if (start < 0) return;
        const auto length = SendMessageW(source, EM_LINELENGTH, start, 0);
        SendMessageW(source, EM_SETSEL, start, start + length);
        const auto first = SendMessageW(source, EM_GETFIRSTVISIBLELINE, 0, 0);
        const auto target = at.line > 2 ? static_cast<LONG>(at.line - 2) : 0;
        SendMessageW(source, EM_LINESCROLL, 0, target - first);
        SendMessageW(source, EM_SCROLLCARET, 0, 0);
    }

    static HWND widget(HWND host, const wchar_t* type, DWORD flags,
                       const wchar_t* name = L"", int id = 0) {
        auto control = CreateWindowExW(0, type, name, WS_CHILD | WS_VISIBLE | flags,
            0, 0, 1, 1, host, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        if (!control) throw std::runtime_error("cannot create debug control");
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        return control;
    }

    void update_signal_list() {
        auto search_for = control_text(search);
        const auto lower = [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); };
        std::transform(search_for.begin(), search_for.end(), search_for.begin(), lower);
        SendMessageW(signals, LB_RESETCONTENT, 0, 0);
        signal_rows.clear();
        if (!session) return;
        for (std::size_t index = 0; index < session->view.signals.size(); ++index) {
            const auto name = widen(session->view.signals[index].name);
            auto folded = name;
            std::transform(folded.begin(), folded.end(), folded.begin(), lower);
            if (folded.find(search_for) == std::wstring::npos) continue;
            const auto row = SendMessageW(signals, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
            if (row < 0) throw std::runtime_error("cannot list a trace signal");
            signal_rows.push_back(index);
        }
    }

    void update_group_list() {
        SendMessageW(group_name, CB_RESETCONTENT, 0, 0);
        for (const auto& item : retained.groups) {
            const auto label = widen(item.first);
            SendMessageW(group_name, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SetWindowTextW(group_name, widen(retained.group).c_str());
    }

    void show_project_entry(const ProjectTreeView::Entry& entry) {
        if (entry.directory) return;
        if (session && entry.local.empty() && entry.archive.compare(0, 4, "rtl/") == 0) {
            show_source({entry.archive.substr(4), 1, 1, 0});
            return;
        }
        project_preview = true;
        const auto title = entry.local.empty() ? widen(entry.archive) : entry.local.wstring();
        SetWindowTextW(location, title.c_str());
        if (!entry.local.empty()) {
            set_project_text(source, read_local_project_preview(entry.local));
        } else if (session && session->read_project_file) {
            set_project_text(source, session->read_project_file(entry.archive));
        }
    }

    void create(HWND host) {
        logo = static_cast<HBITMAP>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
            IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
        if (!logo) throw std::runtime_error("cannot load the embedded Q3AFORMAL logo");
        run_label = widget(host, L"STATIC", 0, L"Run details");
        signal_label = widget(host, L"STATIC", 0, L"Signals");
        project_label = widget(host, L"STATIC", 0, L"Project files");
        wave_label = widget(host, L"STATIC", 0, L"Waveform");
        project.control = widget(host, WC_TREEVIEWW, WS_BORDER | WS_TABSTOP | TVS_HASBUTTONS |
            TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS, L"", ProjectTree);
        TreeView_SetBkColor(project.control, purple_panel);
        TreeView_SetTextColor(project.control, purple_ink);
        TreeView_SetLineColor(project.control, purple_divider);
        run = widget(host, L"EDIT", WS_BORDER | ES_MULTILINE | ES_READONLY | WS_VSCROLL);
        signals = widget(host, L"LISTBOX", WS_BORDER | WS_VSCROLL | LBS_NOTIFY |
            LBS_NOINTEGRALHEIGHT | WS_TABSTOP, L"", SignalList);
        search = widget(host, L"EDIT", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, L"", SignalSearch);
        group_name = widget(host, L"COMBOBOX", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, L"", GroupName);
        SendMessageW(search, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Search signals"));
        SendMessageW(group_name, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"Signal group name"));
        save_group = widget(host, L"BUTTON", BS_PUSHBUTTON | WS_TABSTOP, L"Save group", SaveGroup);
        use_group = widget(host, L"BUTTON", BS_PUSHBUTTON | WS_TABSTOP, L"Use group", UseGroup);
        location = widget(host, L"STATIC", SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS);
        source = widget(host, L"EDIT", WS_BORDER | ES_MULTILINE | ES_READONLY | WS_VSCROLL |
            WS_HSCROLL | ES_AUTOHSCROLL | ES_NOHIDESEL | WS_TABSTOP);
        SendMessageW(source, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(ANSI_FIXED_FONT)), FALSE);
        const std::pair<int, const wchar_t*> actions[]{
            {OpenBundle, L"Open bundle"}, {Previous, L"Previous"}, {Next, L"Next"},
            {Witness, L"Witness"}, {ZoomIn, L"Zoom in"}, {ZoomOut, L"Zoom out"},
            {OpenSession, L"Open session"}, {SaveSession, L"Save session"},
            {OpenProject, L"Project folder"}, {ShowSignal, L"Show signal"},
            {PreviousChange, L"Prev change"}, {NextChange, L"Next change"},
            {Radix, L"Radix"}, {ToggleMarker, L"Mark/clear"}, {GoToMarker, L"Next marker"},
            {FullscreenButton, L"Full screen"}
        };
        for (const auto& [action, label] : actions)
            buttons.push_back(widget(host, L"BUTTON", BS_OWNERDRAW | WS_TABSTOP, label, action));

        update_run_panel();
        update_signal_list();
        update_group_list();
        update_loaded_controls();
        if (session) {
            project.show_archive(*session);
            show_source(session->view.assertion);
        }
    }

    void update_run_panel() {
        if (!run) return;
        if (!session) {
            SetWindowTextW(run, L"No bundle loaded.\r\n\r\nSelect Open bundle to choose and verify a witness bundle.");
            return;
        }
        std::wstring details;
        if (session->describe_cursor) details = widen(session->describe_cursor(viewport.cursor)) + L"\r\n\r\n";
        for (const auto& [label, value] : session->view.run) details += widen(label + "  " + value) + L"\r\n";
        if (!session->view.assumptions.empty()) details += L"\r\nAssumptions\r\n";
        for (const auto& assumption : session->view.assumptions) details += widen(assumption) + L"\r\n";
        SetWindowTextW(run, details.c_str());
    }

    void update_loaded_controls() {
        const bool enabled = loaded();
        for (const auto button : buttons) {
            const auto id = GetDlgCtrlID(button);
            EnableWindow(button, enabled || id == OpenBundle || id == OpenProject || id == FullscreenButton);
        }
        for (const auto control : {signals, search, group_name, save_group, use_group})
            if (control) EnableWindow(control, enabled);
        if (!enabled) {
            if (location) SetWindowTextW(location, L"No bundle loaded. Choose a bundle folder to begin.");
            if (source) SetWindowTextW(source, L"Select Open bundle to verify and load a Q3AFORMAL witness bundle.");
        }
    }

    void paint_chrome(HDC dc, const RECT& client) const {
        const RECT header{0, 0, client.right, 42};
        FillRect(dc, &header, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        BITMAP bitmap{};
        if (logo && GetObjectW(logo, sizeof(bitmap), &bitmap)) {
            if (const auto src = CreateCompatibleDC(dc)) {
                const auto previous = SelectObject(src, logo);
                constexpr int logo_height = 34;
                StretchBlt(dc, 12, 4, MulDiv(bitmap.bmWidth, logo_height, bitmap.bmHeight), logo_height,
                    src, 0, 0, bitmap.bmWidth, bitmap.bmHeight, SRCCOPY);
                SelectObject(src, previous);
                DeleteDC(src);
            }
        }
        SetDCBrushColor(dc, purple_divider);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        for (const auto& split : {vertical_splitter, horizontal_splitter, project_splitter, run_splitter})
            FillRect(dc, &split, brush);
    }

    static void paint_button(const DRAWITEMSTRUCT& item) {
        const auto id = GetDlgCtrlID(item.hwndItem);
        const bool disabled = (item.itemState & ODS_DISABLED) != 0;
        const bool primary = id == OpenBundle && !disabled;
        const auto fill = disabled ? RGB(238, 232, 245) :
            (item.itemState & ODS_SELECTED) ? purple_divider :
            primary ? purple_accent : RGB(236, 222, 253);
        SetDCBrushColor(item.hDC, fill);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        FillRect(item.hDC, &item.rcItem, brush);
        SetDCBrushColor(item.hDC, purple_divider);
        FrameRect(item.hDC, &item.rcItem, brush);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, disabled ? RGB(115, 104, 128) :
            primary && !(item.itemState & ODS_SELECTED) ? RGB(255, 255, 255) : purple_ink);
        const auto label = control_text(item.hwndItem);
        const auto font = SelectObject(item.hDC, GetStockObject(DEFAULT_GUI_FONT));
        auto area = item.rcItem;
        InflateRect(&area, -4, 0);
        DrawTextW(item.hDC, label.c_str(), -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(item.hDC, font);
        if (item.itemState & ODS_FOCUS) {
            auto inner = item.rcItem;
            InflateRect(&inner, -3, -3);
            DrawFocusRect(item.hDC, &inner);
        }
    }

    Splitter splitter_at(POINT point) const {
        if (PtInRect(&vertical_splitter, point)) return Splitter::Columns;
        if (PtInRect(&horizontal_splitter, point)) return Splitter::Workspace;
        if (PtInRect(&project_splitter, point)) return Splitter::Project;
        if (PtInRect(&run_splitter, point)) return Splitter::Run;
        return Splitter::None;
    }

    static void splitter_cursor(Splitter split) {
        SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(split == Splitter::Columns ? 32644 : 32645)));
    }

    void drag_splitter(const RECT& client, int x, int y) {
        if (dragging == Splitter::Columns) {
            left_pane_ratio = static_cast<double>(x) / std::max(1L, client.right);
        } else {
            const auto ratio = static_cast<double>(y - content_top) / std::max(1L, client.bottom - content_top);
            switch (dragging) {
            case Splitter::Workspace: horizontal_split_ratio = ratio; break;
            case Splitter::Project: project_split_ratio = ratio; break;
            case Splitter::Run: run_split_ratio = ratio; break;
            default: break;
            }
        }
        layout(client.right, client.bottom);
        splitter_cursor(dragging);
    }

    void toggle_fullscreen(HWND handle) {
        if (!fullscreen) {
            windowed_placement.length = sizeof(windowed_placement);
            if (!GetWindowPlacement(handle, &windowed_placement))
                throw std::runtime_error("cannot save the current window placement");
            windowed_style = GetWindowLongPtrW(handle, GWL_STYLE);
            windowed_ex_style = GetWindowLongPtrW(handle, GWL_EXSTYLE);
            const auto monitor = MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (!monitor || !GetMonitorInfoW(monitor, &info))
                throw std::runtime_error("cannot identify the display for fullscreen mode");
            SetMenu(handle, nullptr);
            SetWindowLongPtrW(handle, GWL_STYLE,
                windowed_style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
            SetWindowLongPtrW(handle, GWL_EXSTYLE,
                windowed_ex_style & ~static_cast<LONG_PTR>(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE));
            const auto& area = info.rcMonitor;
            if (!SetWindowPos(handle, HWND_TOP, area.left, area.top,
                    area.right - area.left, area.bottom - area.top,
                    SWP_FRAMECHANGED | SWP_NOOWNERZORDER)) {
                SetWindowLongPtrW(handle, GWL_STYLE, windowed_style);
                SetWindowLongPtrW(handle, GWL_EXSTYLE, windowed_ex_style);
                SetMenu(handle, menu_bar);
                throw std::runtime_error("cannot enter fullscreen mode");
            }
            fullscreen = true;
        } else {
            SetWindowLongPtrW(handle, GWL_STYLE, windowed_style);
            SetWindowLongPtrW(handle, GWL_EXSTYLE, windowed_ex_style);
            SetMenu(handle, menu_bar);
            if (!SetWindowPlacement(handle, &windowed_placement) ||
                !SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED))
                throw std::runtime_error("cannot restore the window from fullscreen mode");
            fullscreen = false;
        }
        if (view_menu)
            CheckMenuItem(view_menu, ToggleFullscreen,
                MF_BYCOMMAND | (fullscreen ? MF_CHECKED : MF_UNCHECKED));
        DrawMenuBar(handle);
        InvalidateRect(handle, nullptr, TRUE);
    }

    void exit_fullscreen(HWND handle) {
        if (fullscreen) toggle_fullscreen(handle);
    }

    void layout(int width, int height) {
        constexpr int margin = 10;
        constexpr int gap = 6;
        if (!source || width < 650 || height < 420) return;
        const int right = width - margin;
        const int bottom = height - margin;
        const int content_height = bottom - content_top;
        const auto split_at = [&](double ratio) {
            return content_top + static_cast<int>(content_height * ratio);
        };
        const int left_edge = std::clamp(static_cast<int>(width * left_pane_ratio), 180, width - 320);
        const int left_width = left_edge - margin;
        const int right_x = left_edge + 9;
        const int workspace_split = std::clamp(split_at(horizontal_split_ratio), content_top + 95, bottom - 103);
        const int project_split = std::clamp(split_at(project_split_ratio), content_top + 67, bottom - 201);
        const int run_split = std::clamp(split_at(run_split_ratio), project_split + 133, bottom - 67);
        vertical_splitter = {left_edge + 1, content_top, right_x - 1, bottom};
        horizontal_splitter = {right_x, workspace_split - 3, right, workspace_split + 3};
        project_splitter = {margin, project_split - 3, left_edge, project_split + 3};
        run_splitter = {margin, run_split - 3, left_edge, run_split + 3};

        const int available = width - 2 * margin - (toolbar_columns - 1) * gap;
        for (std::size_t i = 0; i < buttons.size(); ++i) {
            const auto column = static_cast<int>(i % toolbar_columns);
            const auto row = static_cast<int>(i / toolbar_columns);
            const int x = margin + column * gap + column * available / toolbar_columns;
            const int size = (column + 1) * available / toolbar_columns - column * available / toolbar_columns;
            MoveWindow(buttons[i], x, 48 + row * 31, size, 26, TRUE);
        }
        MoveWindow(project_label, margin + 2, content_top, left_width - 2, 18, TRUE);
        MoveWindow(project.control, margin, content_top + 19, left_width, project_split - content_top - 24, TRUE);
        MoveWindow(signal_label, margin + 2, project_split + 7, left_width - 2, 18, TRUE);
        MoveWindow(search, margin, project_split + 26, left_width, 23, TRUE);
        MoveWindow(signals, margin, project_split + 53, left_width, run_split - project_split - 107, TRUE);
        MoveWindow(group_name, margin, run_split - 50, left_width, 120, TRUE);
        const int group_width = (left_width - gap) / 2;
        MoveWindow(save_group, margin, run_split - 26, group_width, 22, TRUE);
        MoveWindow(use_group, margin + group_width + gap, run_split - 26, left_width - group_width - gap, 22, TRUE);
        MoveWindow(run_label, margin + 2, run_split + 7, left_width - 2, 18, TRUE);
        MoveWindow(run, margin, run_split + 26, left_width, bottom - run_split - 26, TRUE);
        MoveWindow(wave_label, right_x + 2, content_top, right - right_x - 2, 18, TRUE);
        plot = {right_x, content_top + 19, right, workspace_split - 5};
        MoveWindow(location, right_x + 2, workspace_split + 7, right - right_x - 2, 20, TRUE);
        MoveWindow(source, right_x, workspace_split + 27, right - right_x, bottom - workspace_split - 27, TRUE);
    }

    bundle::DebugSessionState snapshot() const {
        auto state = retained;
        state.frame = viewport.cursor;
        state.first = viewport.first;
        state.span = static_cast<unsigned>(span);
        state.signals = selected;
        state.source = active_source;
        return state;
    }

    void load_session(const std::filesystem::path& path) {
        auto state = bundle::decode_debug_session(*session, read_session_file(path));
        const auto count = std::min<std::uint64_t>(state.span, session->frame_count);
        const auto centered = state.frame > count / 2 ? state.frame - count / 2 : 0;
        const auto first = state.first.value_or(std::min(centered, session->frame_count - count));
        auto next = window_for(first, first + count - 1, state.frame, state.signals);
        next.radix = state.radix == "Binary" ? 2 : state.radix == "Unsigned" ? 10 : 16;
        next.markers = state.markers;
        selected = state.signals;
        span = state.span;
        viewport = std::move(next);
        if (session->describe_cursor) update_run_panel();
        show_source(state.source);
        retained = std::move(state);
        update_group_list();
    }

    void show_signal_at_source() {
        if (project_preview) {
            SetWindowTextW(location, L"Waveform navigation is available for verified RTL source locations.");
            return;
        }
        const auto line = SendMessageW(source, EM_LINEFROMCHAR, static_cast<WPARAM>(-1), 0);
        if (line < 0) return;
        const auto& signals_by_source = session->view.signals;
        const auto found = std::find_if(signals_by_source.begin(), signals_by_source.end(), [&](const auto& signal) {
            return signal.location.file == active_source.file &&
                signal.location.line == static_cast<std::uint64_t>(line) + 1;
        });
        if (found == signals_by_source.end()) {
            SetWindowTextW(location, L"No waveform signal is mapped to this RTL line.");
            return;
        }
        const auto index = static_cast<std::size_t>(found - signals_by_source.begin());
        auto row = std::find(signal_rows.begin(), signal_rows.end(), index);
        if (row == signal_rows.end()) {
            SetWindowTextW(search, L"");
            row = std::find(signal_rows.begin(), signal_rows.end(), index);
        }
        if (row == signal_rows.end()) return;
        SendMessageW(signals, LB_SETCURSEL, static_cast<WPARAM>(row - signal_rows.begin()), 0);
        command(nullptr, SignalList, LBN_SELCHANGE);
    }


    void command(HWND owner, int action, int notification) {
        if (action == OpenBundle) {
            const auto directory = test_bundle_path.empty()
                ? pick_directory(owner, L"Select a Q3AFORMAL witness bundle folder") :
                    std::optional<std::filesystem::path>{test_bundle_path};
            if (!directory) return;
            SetWindowTextW(location, L"Verifying bundle and witness. Please wait...");
            UpdateWindow(location);
            load_bundle(*directory);
            return;
        }
        if (action == OpenProject) {
            if (const auto directory = pick_directory(owner, L"Select a project directory to browse"))
                project.show_local(*directory);
            return;
        }
        if (action == FullscreenButton) {
            toggle_fullscreen(owner);
            return;
        }
        if (!session) return;
        switch (action) {
        case Previous:
            read(viewport.first > span ? viewport.first - span : 0, viewport.cursor);
            break;
        case Next:
            read(viewport.last + 1, viewport.cursor);
            break;
        case Witness:
            jump_to_witness();
            show_source(session->view.assertion);
            break;
        case ZoomIn:
        case ZoomOut:
            span = action == ZoomIn ? std::max<std::uint64_t>(16, span / 2)
                                    : std::min<std::uint64_t>(64, span * 2);
            read(viewport.cursor > span / 2 ? viewport.cursor - span / 2 : 0, viewport.cursor);
            break;
        case OpenSession:
        case SaveSession: {
            const bool save = action == SaveSession;
            const auto path = test_path.empty() ? session_path(owner, save) : std::optional{test_path};
            if (path) {
                if (save) write_session_file(*path, *session, snapshot());
                else load_session(*path);
            }
            break;
        }
        case SignalSearch:
            if (notification == EN_CHANGE) update_signal_list();
            break;
        case SaveGroup: {
            const auto name = narrow(control_text(group_name));
            if (name.empty() || name.size() > 80)
                throw std::invalid_argument("enter a group name with 1 to 80 UTF-8 bytes");
            if (selected.empty()) throw std::invalid_argument("select at least one waveform signal");
            retained.groups[name] = selected;
            retained.group = name;
            update_group_list();
            break;
        }
        case UseGroup: {
            const auto name = narrow(control_text(group_name));
            const auto group = retained.groups.find(name);
            if (group == retained.groups.end()) throw std::invalid_argument("select a saved waveform group");
            selected = group->second;
            retained.group = name;
            read(viewport.first, viewport.cursor);
            break;
        }
        case ToggleMarker: {
            const auto at = std::find(retained.markers.begin(), retained.markers.end(), viewport.cursor);
            if (at != retained.markers.end()) retained.markers.erase(at);
            else if (retained.markers.size() < 128) retained.markers.push_back(viewport.cursor);
            else throw std::runtime_error("debug session has reached the marker limit");
            viewport.markers = retained.markers;
            break;
        }
        case GoToMarker: {
            if (retained.markers.empty()) {
                SetWindowTextW(location, L"No session markers.");
                break;
            }
            auto frame = *std::min_element(retained.markers.begin(), retained.markers.end());
            std::optional<std::uint64_t> next;
            for (const auto marker : retained.markers) {
                if (marker > viewport.cursor && (!next || marker < *next)) next = marker;
            }
            if (next) frame = *next;
            read(frame > span / 2 ? frame - span / 2 : 0, frame);
            break;
        }
        case Radix:
            retained.radix = retained.radix == "Hex" ? "Binary" : retained.radix == "Binary" ? "Unsigned" : "Hex";
            read(viewport.first, viewport.cursor);
            break;
        case PreviousChange:
        case NextChange: {
            if (selected.empty()) break;
            const auto control_index = SendMessageW(signals, LB_GETCURSEL, 0, 0);
            const auto& name = control_index < 0 ? selected.front() :
                session->view.signals.at(signal_rows.at(static_cast<std::size_t>(control_index))).name;
            const auto found = bundle::find_native_wave_change(*session, name, viewport.cursor, action == NextChange);
            if (found) read(*found > span / 2 ? *found - span / 2 : 0, *found);
            else SetWindowTextW(location, action == NextChange ? L"No later transition." : L"No earlier transition.");
            break;
        }
        case ShowSignal:
            show_signal_at_source();
            break;
        case SignalList: {
            if (notification != LBN_SELCHANGE) break;
            const auto index = SendMessageW(signals, LB_GETCURSEL, 0, 0);
            if (index < 0 || static_cast<std::size_t>(index) >= signal_rows.size()) break;
            const auto& signal = session->view.signals[signal_rows[static_cast<std::size_t>(index)]];
            if (std::find(selected.begin(), selected.end(), signal.name) == selected.end()) {
                if (selected.size() < 16) selected.push_back(signal.name);
                else selected.back() = signal.name;
                read(viewport.first, viewport.cursor);
            }
            show_source(signal.location);
            break;
        }
        default:
            break;
        }
    }
};

LRESULT CALLBACK on_message(HWND handle, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
        const auto data = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data->lpCreateParams));
    }
    auto* state = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!state) return DefWindowProcW(handle, message, wp, lp);
    try {
        switch (message) {
        case WM_CREATE: {
            state->create(handle);
            RECT client{};
            if (!GetClientRect(handle, &client)) return -1;
            state->layout(client.right, client.bottom);
            if (state->session) state->show_source(state->session->view.assertion);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
            limits->ptMinTrackSize = {682, 505};
            return 0;
        }
        case WM_SIZE:
            state->layout(LOWORD(lp), HIWORD(lp));
            InvalidateRect(handle, nullptr, TRUE);
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            state->dragging = state->splitter_at(at);
            if (state->dragging != Splitter::None) {
                SetCapture(handle);
                state->splitter_cursor(state->dragging);
                return 0;
            }
            if (state->session && PtInRect(&state->plot, at)) {
                state->viewport.cursor = sample_at_pixel(state->plot, state->viewport, at.x);
                if (state->session->describe_cursor) state->update_run_panel();
                InvalidateRect(handle, &state->plot, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (state->dragging != Splitter::None) {
                RECT client{};
                GetClientRect(handle, &client);
                state->drag_splitter(client, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
                InvalidateRect(handle, nullptr, TRUE);
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (state->dragging != Splitter::None) {
                state->dragging = Splitter::None;
                if (GetCapture() == handle) ReleaseCapture();
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            state->dragging = Splitter::None;
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT at{};
                if (GetCursorPos(&at) && ScreenToClient(handle, &at)) {
                    const auto split = state->splitter_at(at);
                    if (split != Splitter::None) {
                        state->splitter_cursor(split);
                        return TRUE;
                    }
                }
            }
            break;
        case WM_NOTIFY: {
            const auto& notification = *reinterpret_cast<const NMHDR*>(lp);
            if (notification.hwndFrom != state->project.control) break;
            if (notification.code == TVN_ITEMEXPANDINGW) {
                const auto& node = *reinterpret_cast<const NMTREEVIEWW*>(lp);
                if (node.action == TVE_EXPAND) state->project.populate(node.itemNew.hItem, node.itemNew.lParam);
            } else if (notification.code == TVN_SELCHANGEDW) {
                const auto& node = *reinterpret_cast<const NMTREEVIEWW*>(lp);
                if (const auto entry = state->project.entry(node.itemNew.lParam))
                    state->show_project_entry(*entry);
            }
            return 0;
        }
        case WM_ERASEBKGND: {
            RECT client{};
            GetClientRect(handle, &client);
            if (state->surface) {
                FillRect(reinterpret_cast<HDC>(wp), &client, state->surface);
                return TRUE;
            }
            break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (state->surface) {
                const auto dc = reinterpret_cast<HDC>(wp);
                SetBkColor(dc, purple_panel);
                SetTextColor(dc, purple_ink);
                return reinterpret_cast<LRESULT>(state->surface);
            }
            break;
        case WM_DRAWITEM:
            if (reinterpret_cast<const DRAWITEMSTRUCT*>(lp)->CtlType == ODT_BUTTON) {
                state->paint_button(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
                return TRUE;
            }
            break;
        case WM_COMMAND: {
            // Menus use notification 0, accelerators use 1, and both have no control HWND.
            const bool menu_or_shortcut = lp == 0 && (HIWORD(wp) == 0 || HIWORD(wp) == 1);
            if (menu_or_shortcut && LOWORD(wp) == ToggleFullscreen) {
                state->toggle_fullscreen(handle);
                return 0;
            }
            if (menu_or_shortcut && LOWORD(wp) == ExitFullscreen) {
                state->exit_fullscreen(handle);
                return 0;
            }
            if (HIWORD(wp) == 0 && LOWORD(wp) == ShowAbout) {
                show_about_dialog(handle);
                return 0;
            }
            state->command(handle, LOWORD(wp), HIWORD(wp));
            InvalidateRect(handle, &state->plot, FALSE);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(handle, &paint);
            if (dc && state->plot.right > state->plot.left && state->session) {
                try {
                    paint_waveform(dc, state->plot, state->viewport);
                    ++state->completed_paints;
                }
                catch (...) { EndPaint(handle, &paint); throw; }
            } else if (dc && state->plot.right > state->plot.left) {
                FillRect(dc, &state->plot, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, purple_accent);
                RECT message = state->plot;
                DrawTextW(dc, L"Open a verified Q3AFORMAL bundle to view its waveform and RTL source.",
                    -1, &message, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            if (dc) {
                RECT client{};
                GetClientRect(handle, &client);
                state->paint_chrome(dc, client);
            }
            EndPaint(handle, &paint);
            return 0;
        }
        case WM_DESTROY:
            state->closed = true;
            if (state->menu_bar) {
                SetMenu(handle, nullptr);
                DestroyMenu(state->menu_bar);
                state->menu_bar = nullptr;
                state->view_menu = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        default:
            break;
        }
    } catch (const std::exception& error) {
        try { state->failure = widen(error.what()); }
        catch (...) { state->failure = L"Debug operation failed."; }
        if (state->location) SetWindowTextW(state->location, state->failure.c_str());
        return message == WM_CREATE ? -1 : 0;
    }
    return DefWindowProcW(handle, message, wp, lp);
}

HMENU create_debug_menu(Window& state) {
    const auto menu_bar = CreateMenu();
    const auto view_menu = CreatePopupMenu();
    const auto help_menu = CreatePopupMenu();
    if (!menu_bar || !view_menu || !help_menu) {
        if (menu_bar) DestroyMenu(menu_bar);
        if (view_menu) DestroyMenu(view_menu);
        if (help_menu) DestroyMenu(help_menu);
        throw std::runtime_error("cannot create the native debug menu");
    }
    if (!AppendMenuW(view_menu, MF_STRING, ToggleFullscreen, L"Full Screen\tF11") ||
        !AppendMenuW(help_menu, MF_STRING, ShowAbout, L"About Q3AFORMAL...") ||
        !AppendMenuW(menu_bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view_menu), L"View") ||
        !AppendMenuW(menu_bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help_menu), L"Help")) {
        DestroyMenu(menu_bar);
        throw std::runtime_error("cannot populate the native debug menu");
    }
    state.menu_bar = menu_bar;
    state.view_menu = view_menu;
    return menu_bar;
}

HWND create_debug_window(Window& state) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_TREEVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) throw std::runtime_error("cannot initialize the native project tree");
    WNDCLASSW kind{};
    kind.lpfnWndProc = on_message;
    kind.hInstance = GetModuleHandleW(nullptr);
    kind.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    kind.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    kind.lpszClassName = window_class;
    if (!RegisterClassW(&kind) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("cannot register the native debug window");
    const auto menu = create_debug_menu(state);
    const auto handle = CreateWindowExW(0, window_class, L"Q3AFormal Debug", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1150, 730, nullptr, menu, kind.hInstance, &state);
    if (!handle) {
        DestroyMenu(menu);
        state.menu_bar = nullptr;
        state.view_menu = nullptr;
        throw std::runtime_error("cannot create the native debug window");
    }
    return handle;
}

auto create_debug_shortcuts() {
    ACCEL shortcuts[]{
        {FVIRTKEY, VK_F11, ToggleFullscreen},
        {FVIRTKEY, VK_ESCAPE, ExitFullscreen}
    };
    const auto accelerator = CreateAcceleratorTableW(shortcuts,
        static_cast<int>(sizeof(shortcuts) / sizeof(shortcuts[0])));
    if (!accelerator) throw std::runtime_error("cannot create native GUI keyboard shortcuts");
    return std::unique_ptr<std::remove_pointer_t<HACCEL>, decltype(&DestroyAcceleratorTable)>(
        accelerator, &DestroyAcceleratorTable);
}

int run_debug_message_loop(HWND handle) {
    const auto accelerator = create_debug_shortcuts();
    MSG incoming{};
    BOOL status;
    while ((status = GetMessageW(&incoming, nullptr, 0, 0)) > 0) {
        if (TranslateAcceleratorW(handle, accelerator.get(), &incoming)) continue;
        if (!IsDialogMessageW(handle, &incoming)) {
            TranslateMessage(&incoming);
            DispatchMessageW(&incoming);
        }
    }
    if (status < 0) DestroyWindow(handle);
    return status < 0 ? 1 : 0;
}

} // namespace

WaveViewport read_verified_viewport(const bundle::VerifiedDebugSession& session,
    std::uint64_t first, std::uint64_t last, std::uint64_t cursor,
    const std::vector<std::string>& selected) {
    return bundle::read_native_wave_viewport(session, first, last, cursor, selected);
}

int run_native_debug(const bundle::VerifiedDebugSession& session, const std::filesystem::path& test_path) {
    Window state(session);
    state.test_path = test_path;
    const auto handle = create_debug_window(state);
    if (!test_path.empty()) {
        const auto highlighted = SendMessageW(state.source, EM_LINEFROMCHAR, static_cast<WPARAM>(-1), 0);
        if (highlighted < 0 || static_cast<std::uint64_t>(highlighted) + 1 != session.view.assertion.line) {
            DestroyWindow(handle);
            throw std::runtime_error("the initial source selection does not identify the assertion line");
        }
        const auto first_visible = SendMessageW(state.source, EM_GETFIRSTVISIBLELINE, 0, 0);
        RECT source_bounds{};
        GetClientRect(state.source, &source_bounds);
        const auto source_dc = GetDC(state.source);
        if (!source_dc) {
            DestroyWindow(handle);
            throw std::runtime_error("cannot inspect the native source panel");
        }
        const auto old_font = SelectObject(source_dc, reinterpret_cast<HGDIOBJ>(SendMessageW(state.source, WM_GETFONT, 0, 0)));
        TEXTMETRICW metrics{};
        const bool metrics_available = GetTextMetricsW(source_dc, &metrics) != FALSE;
        if (old_font) SelectObject(source_dc, old_font);
        ReleaseDC(state.source, source_dc);
        if (!metrics_available || first_visible < 0 || first_visible > highlighted || metrics.tmHeight == 0 ||
            highlighted - first_visible >= source_bounds.bottom / metrics.tmHeight) {
            DestroyWindow(handle);
            throw std::runtime_error("the assertion source line is outside the visible source panel");
        }
        const auto cursor_visible = [&] {
            return !session.describe_cursor || control_text(state.run).find(
                widen(session.describe_cursor(state.viewport.cursor))) == 0;
        };
        const bool initial_cursor = cursor_visible();
        const auto initially_uncached = state.uncached_windows;
        const auto moved_cursor = (state.viewport.cursor + 1) % session.frame_count;
        state.read(state.viewport.first, moved_cursor);
        const bool cached = state.uncached_windows == initially_uncached && state.viewport.cursor == moved_cursor && cursor_visible();
        const auto before = state.viewport.first;
        SendMessageW(handle, WM_COMMAND, Previous, 0);
        const bool previous = before == 0 || state.viewport.first < before;
        SendMessageW(handle, WM_COMMAND, Witness, 0);
        const bool witness = state.viewport.cursor == session.candidate_frame && cursor_visible();
        SendMessageW(handle, WM_COMMAND, ZoomIn, 0);
        const bool zoom = state.viewport.last - state.viewport.first < 32;
        const auto signal = std::find_if(session.view.signals.begin(), session.view.signals.end(),
            [](const auto& entry) { return entry.location.line > 0 && !entry.location.file.empty(); });
        bool source = false;
        if (signal != session.view.signals.end()) {
            SendMessageW(state.signals, LB_SETCURSEL, signal - session.view.signals.begin(), 0);
            SendMessageW(handle, WM_COMMAND, MAKEWPARAM(SignalList, LBN_SELCHANGE), 0);
            wchar_t title[256]{};
            GetWindowTextW(state.location, title, 256);
            source = title[0] != L'\0';
        }

        bool restored = false, reverse = false;
        if (source && !test_path.empty()) {
            SendMessageW(handle, WM_COMMAND, ToggleMarker, 0);
            SetWindowTextW(state.group_name, L"Window signals");
            SendMessageW(handle, WM_COMMAND, SaveGroup, 0);
            const auto before_save = state.snapshot();
            SendMessageW(handle, WM_COMMAND, SaveSession, 0);
            SendMessageW(handle, WM_COMMAND, Previous, 0);
            SendMessageW(handle, WM_COMMAND, ZoomOut, 0);
            state.retained.markers.clear();
            state.retained.groups.clear();
            SendMessageW(handle, WM_COMMAND, OpenSession, 0);
            const auto after_load = state.snapshot();
            restored = before_save.frame == after_load.frame && before_save.first == after_load.first &&
                before_save.span == after_load.span && before_save.signals == after_load.signals &&
                before_save.markers.size() == 1 && before_save.markers == after_load.markers &&
                before_save.group == "Window signals" && before_save.group == after_load.group &&
                before_save.groups == after_load.groups &&
                state.viewport.markers == before_save.markers &&
                before_save.source.file == after_load.source.file && before_save.source.line == after_load.source.line;
            SendMessageW(state.signals, LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
            SendMessageW(handle, WM_COMMAND, ShowSignal, 0);
            reverse = SendMessageW(state.signals, LB_GETCURSEL, 0, 0) >= 0;
        }

        const auto expected_group = state.selected;
        state.selected.clear();
        SetWindowTextW(state.group_name, L"Window signals");
        SendMessageW(handle, WM_COMMAND, UseGroup, 0);
        const bool group = state.selected == expected_group && !state.selected.empty();
        SetWindowTextW(state.search, L"__q3a_no_matching_signal__");
        const bool filtered = SendMessageW(state.signals, LB_GETCOUNT, 0, 0) == 0;
        SetWindowTextW(state.search, L"");
        const bool search = filtered &&
            SendMessageW(state.signals, LB_GETCOUNT, 0, 0) == static_cast<LRESULT>(session.view.signals.size());
        const auto original_radix = state.viewport.radix;
        SendMessageW(handle, WM_COMMAND, Radix, 0);
        const bool radix = original_radix != state.viewport.radix;
        bool change = session.frame_count == 1;
        for (std::size_t index = 0; !change && index < session.view.signals.size(); ++index) {
            const auto& name = session.view.signals[index].name;
            const auto sampling = session.view.sampling_lanes.find(name);
            if (sampling != session.view.sampling_lanes.end() && sampling->second == bundle::SamplingLane::MaskHigh)
                continue;
            const auto expected = sampling != session.view.sampling_lanes.end() &&
                sampling->second == bundle::SamplingLane::EverySample
                ? std::optional<std::uint64_t>{1} : session.find_transition(name, 0, true);
            if (!expected) continue;
            state.read(0, 0);
            SendMessageW(state.signals, LB_SETCURSEL, index, 0);
            SendMessageW(handle, WM_COMMAND, NextChange, 0);
            change = state.viewport.cursor == *expected;
            break;
        }

        DestroyWindow(handle);
        if (!initial_cursor || !cached || !previous || !witness || !zoom || !source || !restored || !reverse || !group || !search || !radix || !change || !state.closed || !state.failure.empty())
            throw std::runtime_error("native debug window smoke test failed");
        return 0;
    }
    ShowWindow(handle, SW_SHOW);
    UpdateWindow(handle);
    return run_debug_message_loop(handle);
}

int run_native_debug_empty() {
    Window state;
    const auto handle = create_debug_window(state);
    ShowWindow(handle, SW_SHOW);
    UpdateWindow(handle);
    return run_debug_message_loop(handle);
}

int qualify_native_debug_empty(const std::filesystem::path& bundle_path) {
    Window state;
    state.test_bundle_path = bundle_path;
    const auto handle = create_debug_window(state);
    const bool starts_empty = !state.loaded() && !state.buttons.empty() &&
        IsWindowEnabled(state.buttons.front()) &&
        !IsWindowEnabled(state.buttons.at(1)) &&
        control_text(state.run).find(L"No bundle loaded.") == 0;
    if (!starts_empty) {
        DestroyWindow(handle);
        throw std::runtime_error("standalone native GUI did not start empty");
    }
    SendMessageW(handle, WM_COMMAND, OpenBundle, 0);
    const bool loaded = state.loaded() && state.session->frame_count > 0 &&
        !state.selected.empty() && !state.window_cache.empty() &&
        SendMessageW(state.signals, LB_GETCOUNT, 0, 0) > 0 &&
        IsWindowEnabled(state.buttons.at(1)) && state.failure.empty();
    if (!loaded) {
        DestroyWindow(handle);
        if (!state.failure.empty())
            throw std::runtime_error("native GUI bundle load failed: " + narrow(state.failure));
        throw std::runtime_error("native GUI bundle load did not activate the waveform controls");
    }
    const auto select_manifest = [&]() {
        const auto root = TreeView_GetRoot(state.project.control);
        for (auto item = TreeView_GetChild(state.project.control, root); item;
             item = TreeView_GetNextSibling(state.project.control, item)) {
            wchar_t label[32]{};
            TVITEMW details{};
            details.hItem = item;
            details.mask = TVIF_TEXT;
            details.pszText = label;
            details.cchTextMax = 32;
            if (SendMessageW(state.project.control, TVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&details)) &&
                std::wstring_view(label) == L"project.q3a") {
                return TreeView_SelectItem(state.project.control, item) &&
                    control_text(state.source).find(L"Q3AFORMAL_PROJECT") != std::wstring::npos;
            }
        }
        return false;
    };
    const auto archive_root = TreeView_GetRoot(state.project.control);
    const bool archive_expanded = archive_root &&
        (TreeView_GetItemState(state.project.control, archive_root, TVIS_EXPANDED) & TVIS_EXPANDED);
    const auto shortcuts = create_debug_shortcuts();
    const auto press = [&](WPARAM key, bool fullscreen) {
        MSG message{};
        message.hwnd = state.search;
        message.message = WM_KEYDOWN;
        message.wParam = key;
        const bool translated = TranslateAcceleratorW(handle, shortcuts.get(), &message) != 0;
        if (translated && state.fullscreen == fullscreen && state.failure.empty()) return true;
        std::cerr << "Q3A_NATIVE_GUI_SHORTCUT key=" << (key == VK_F11 ? "F11" : "Esc")
                  << " translated=" << translated << " fullscreen=" << state.fullscreen
                  << " expected=" << fullscreen << " window_error=" << !state.failure.empty() << '\n';
        return false;
    };
    // A hidden test window may become visible when Windows restores SW_SHOWNORMAL.
    const auto decorations = [&] { return GetWindowLongPtrW(handle, GWL_STYLE) & WS_OVERLAPPEDWINDOW; };
    const auto windowed = decorations();
    WINDOWPLACEMENT before{};
    before.length = sizeof(before);
    WINDOWPLACEMENT after = before;
    const bool shortcuts_work = GetWindowPlacement(handle, &before) &&
        press(VK_ESCAPE, false) &&
        press(VK_F11, true) &&
        press(VK_F11, false) &&
        press(VK_F11, true) &&
        press(VK_ESCAPE, false) &&
        GetWindowPlacement(handle, &after) &&
        EqualRect(&before.rcNormalPosition, &after.rcNormalPosition) &&
        before.showCmd == after.showCmd &&
        decorations() == windowed &&
        GetMenu(handle) == state.menu_bar && state.failure.empty();
    if (!shortcuts_work) {
        std::cerr << "Q3A_NATIVE_GUI_PLACEMENT windows=" << before.showCmd << '/' << after.showCmd
                  << " rect_equal=" << EqualRect(&before.rcNormalPosition, &after.rcNormalPosition)
                  << " style_equal=" << (decorations() == windowed)
                  << " menu_restored=" << (GetMenu(handle) == state.menu_bar) << '\n';
    }
    ShowWindow(handle, SW_HIDE);
    const bool archive_opened = archive_expanded && select_manifest();
    bool local_opened = false;
    if (archive_opened) {
        state.project.show_local(bundle_path / "source-snapshot");
        local_opened = select_manifest();
    }
    const bool read_only = (GetWindowLongPtrW(state.source, GWL_STYLE) & ES_READONLY) != 0;
    const bool grid = state.buttons.size() == 16 && [&] {
        RECT first{}, eighth{}, ninth{}, last{}, client{};
        GetWindowRect(state.buttons[0], &first);
        GetWindowRect(state.buttons[7], &eighth);
        GetWindowRect(state.buttons[8], &ninth);
        GetWindowRect(state.buttons[15], &last);
        GetClientRect(handle, &client);
        return first.top == eighth.top && ninth.top == last.top && first.left == ninth.left &&
            ninth.top > first.bottom && last.right - first.left <= client.right;
    }();
    RECT client{};
    GetClientRect(handle, &client);
    const auto right_split = state.horizontal_splitter.top;
    const auto left_split = state.project_splitter.top;
    state.dragging = Splitter::Workspace;
    state.drag_splitter(client, 0, content_top + 120);
    const bool workspace_resized =
        state.horizontal_splitter.top != right_split && state.project_splitter.top == left_split;
    state.dragging = Splitter::Project;
    state.drag_splitter(client, 0, content_top + 75);
    const bool project_resized = state.project_splitter.top != left_split;
    const auto column = state.vertical_splitter.left;
    state.dragging = Splitter::Columns;
    state.drag_splitter(client, client.right / 3, 0);
    const bool columns_resized = state.vertical_splitter.left != column;
    state.dragging = Splitter::None;
    SetWindowPos(handle, nullptr, 0, 0, 690, 515, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    GetClientRect(handle, &client);
    const bool fits_small_window = state.plot.right <= client.right &&
        state.run_splitter.bottom < client.bottom && state.plot.bottom > state.plot.top;
    DestroyWindow(handle);
    if (!shortcuts_work)
        throw std::runtime_error("native GUI F11 or Escape fullscreen shortcut failed");
    std::cout << "Q3A_NATIVE_GUI_FULLSCREEN_SHORTCUTS VERIFIED\n";
    if (!archive_opened || !local_opened || !read_only || !grid || !state.logo ||
        !workspace_resized || !project_resized || !columns_resized || !fits_small_window)
        throw std::runtime_error("native project tree, read-only preview, or responsive layout failed");
    std::cout << "Q3A_NATIVE_GUI_PROJECT_AND_LAYOUT VERIFIED\n";
    if (!state.closed)
        throw std::runtime_error("standalone native GUI did not close cleanly after loading a verified bundle");
    std::cout << "Q3A_NATIVE_GUI_EMPTY_LOAD VERIFIED\n";
    return 0;
}

int capture_native_workload(const bundle::VerifiedDebugSession& session, const NativeCaptureRequest& request,
                            std::ostream& output) {
    const auto visible = request.show_window;
    if (request.span != 64 || session.view.selected.size() != 16 || request.viewports.empty())
        throw std::invalid_argument("invalid frozen GUI workload dimensions");
    Window state(session, request.span);
    std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> handle(create_debug_window(state), &DestroyWindow);
    const auto hwnd = handle.get();
    if (visible) ShowWindow(hwnd, SW_SHOW);

    const auto emit_viewport = [&](const std::chrono::steady_clock::time_point start, bool cache_hit) {
        if (!state.failure.empty() || state.closed ||
            visible_wave_lanes(state.plot, state.viewport) != session.view.selected.size()) {
            throw std::runtime_error("could not paint all selected workload lanes");
        }
        if (visible) {
            const auto paints = state.completed_paints;
            if (!InvalidateRect(hwnd, &state.plot, FALSE) || !UpdateWindow(hwnd) || !GdiFlush() ||
                state.completed_paints != paints + 1 || !IsWindowVisible(hwnd) || !state.failure.empty()) {
                throw std::runtime_error("visible viewport repaint did not finish");
            }
        } else {
            const auto dc = CreateCompatibleDC(nullptr);
            if (!dc) throw std::runtime_error("cannot create the workload GDI surface");
            std::unique_ptr<std::remove_pointer_t<HDC>, decltype(&DeleteDC)> dc_owner(dc, &DeleteDC);
            std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> bitmap(
                CreateBitmap(state.plot.right, state.plot.bottom, 1, 32, nullptr), &DeleteObject);
            if (!bitmap) throw std::runtime_error("cannot create the workload GDI bitmap");
            const auto previous = SelectObject(dc, bitmap.get());
            if (!previous || previous == HGDI_ERROR) throw std::runtime_error("cannot select workload bitmap");
            try { paint_waveform(dc, state.plot, state.viewport); }
            catch (...) { SelectObject(dc, previous); throw; }
            SelectObject(dc, previous);
        }

        output << "{\"frame\":" << state.viewport.cursor << ",\"first\":" << state.viewport.first
               << ",\"last\":" << state.viewport.last << ",\"access\":\""
               << (cache_hit ? "adjacent_cached" : "cold") << '"';
        if (visible) {
            const auto elapsed = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            output << ",\"elapsed_ms\":" << std::setprecision(9) << elapsed;
        }
        output << ",\"values\":[";
        for (std::size_t i = 0; i < state.viewport.signals.size(); ++i) {
            const auto& samples = state.viewport.signals[i].changes;
            const auto active = std::find_if(samples.rbegin(), samples.rend(),
                [&](const auto& sample) { return sample.frame <= state.viewport.cursor; });
            if (active == samples.rend()) throw std::runtime_error("viewport lacks the cursor sample");
            if (i != 0) output << ',';
            output << "\"0x" << active->value.hex() << '"';
        }
        output << "]}";
    };

    output << "{\"initial_viewport\":";
    emit_viewport(request.started, false);
    output << ",\"viewports\":[";
    bool first_view = true;
    for (const auto& [first, frame] : request.viewports) {
        const auto from = visible ? std::chrono::steady_clock::now() : request.started;
        const auto reads = state.uncached_windows;
        state.read(first, frame);
        if (state.viewport.first != first || frame < first || frame > state.viewport.last)
            throw std::invalid_argument("workload requested a clamped or offscreen sample");
        if (!first_view) output << ',';
        first_view = false;
        emit_viewport(from, reads == state.uncached_windows);
    }
    output << "],\"signal_count\":" << session.view.signals.size() << ",\"source_cross_probe\":";
    const bool source_backed = session.view.sources.count(session.view.assertion.file) != 0;
    if (source_backed) {
        const auto found = std::find_if(session.view.signals.begin(), session.view.signals.end(),
            [&](const auto& signal) { return signal.location.line > 0 &&
                session.view.sources.count(signal.location.file) != 0; });
        if (found == session.view.signals.end())
            throw std::runtime_error("workload has no source-mapped signal");
        const auto row = static_cast<WPARAM>(found - session.view.signals.begin());
        SendMessageW(state.signals, LB_SETCURSEL, row, 0);
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(SignalList, LBN_SELCHANGE), 0);
        if (state.active_source.file != found->location.file || state.active_source.line != found->location.line)
            throw std::runtime_error("workload signal cross-probe selected a different source line");
        SendMessageW(state.signals, LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
        SendMessageW(hwnd, WM_COMMAND, ShowSignal, 0);
        if (SendMessageW(state.signals, LB_GETCURSEL, 0, 0) < 0)
            throw std::runtime_error("workload source cross-probe did not select a signal");
        SendMessageW(hwnd, WM_COMMAND, Witness, 0);
        if (state.active_source.file != session.view.assertion.file ||
            state.active_source.line != session.view.assertion.line)
            throw std::runtime_error("workload could not restore the assertion location");

        state.test_path = request.session_output;
        const auto before = state.snapshot();
        SendMessageW(hwnd, WM_COMMAND, SaveSession, 0);
        state.read(before.first.value(), (before.frame + 1) % session.frame_count);
        SendMessageW(hwnd, WM_COMMAND, OpenSession, 0);
        const auto restored = state.snapshot();
        if (!state.failure.empty() || before.frame != restored.frame || before.first != restored.first ||
            before.span != restored.span || before.signals != restored.signals)
            throw std::runtime_error("workload session restore round trip did not match");
        const auto& location = session.view.assertion;
        std::istringstream source_text(session.view.sources.at(location.file));
        std::string line;
        for (std::size_t i = 0; i < location.line && std::getline(source_text, line); ++i) {}
        const auto declaration = std::string("p_hold: assert property");
        if (line.find(declaration) == std::string::npos)
            throw std::runtime_error("workload assertion text did not match the verified source line");
        const auto position = location.file + ':' + std::to_string(location.line) + ':' + std::to_string(location.column);
        output << "true,\"session_restore\":true,\"assertion\":{\"location\":" << std::quoted(position)
               << ",\"text\":" << std::quoted(declaration) << '}';
    } else {
        output << "false,\"session_restore\":false";
    }
    output << ",\"mode\":\"" << (visible ? "VISIBLE_WIN32_WORKSPACE" : "OFFSCREEN_UNTIMED") << "\"}\n";
    return 0;
}

} // namespace q3a::debug

