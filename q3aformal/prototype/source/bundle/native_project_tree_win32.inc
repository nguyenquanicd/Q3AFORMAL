// Included by the Win32 debugger after its UTF-8 conversion helpers.
constexpr DWORD project_preview_bytes = 2 * 1024 * 1024;

std::string read_local_project_preview(const std::filesystem::path& path) {
    const auto file = CreateFileW(bundle::detail::windows_file_path(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open the project file");
    struct Handle {
        HANDLE value;
        ~Handle() { CloseHandle(value); }
    } handle{file};
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        throw std::runtime_error("project preview requires a regular file");
    const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    std::string bytes(static_cast<std::size_t>(std::min<std::uint64_t>(size, project_preview_bytes)), '\0');
    DWORD received = 0;
    if (!bytes.empty() && !ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &received, nullptr))
        throw std::runtime_error("cannot read the project file");
    bytes.resize(received);
    return bytes;
}

void set_project_text(HWND control, std::string_view bytes) {
    std::wstring decoded;
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    if (bytes.find('\0') == std::string_view::npos) {
        try { decoded = widen(std::string(bytes)); }
        catch (const std::runtime_error&) {
            // A fixed-length prefix may end within a UTF-8 character.
            if (bytes.size() >= project_preview_bytes - 3) {
                for (int skip = 1; skip <= 3 && decoded.empty(); ++skip) {
                    try { decoded = widen(std::string(bytes.substr(0, bytes.size() - skip))); }
                    catch (const std::runtime_error&) {}
                }
            }
        }
    }
    if (!bytes.empty() && decoded.empty()) {
        constexpr std::size_t hex_preview_bytes = 4096;
        std::wostringstream hex;
        hex << L"Binary or non-UTF-8 file. Read-only hexadecimal preview.\r\n\r\n";
        hex << std::hex << std::setfill(L'0');
        for (std::size_t i = 0; i < std::min(bytes.size(), hex_preview_bytes); ++i) {
            if (i % 16 == 0) hex << std::setw(8) << i << L"  ";
            hex << std::setw(2) << static_cast<unsigned>(static_cast<unsigned char>(bytes[i])) << L' ';
            if (i % 16 == 15) hex << L"\r\n";
        }
        decoded = hex.str();
    }
    std::wstring text;
    text.reserve(decoded.size());
    wchar_t previous = L'\0';
    for (const auto ch : decoded) {
        if (ch == L'\n' && previous != L'\r') text += L'\r';
        text += ch;
        previous = ch;
    }
    if (bytes.size() >= project_preview_bytes - 3)
        text += L"\r\n\r\n[Preview limited to the first 2 MiB.]";
    SetWindowTextW(control, text.c_str());
}

struct ProjectTreeView {
    struct Entry {
        std::string archive;
        std::filesystem::path local;
        bool directory = false;
        bool populated = true;
    };

    HWND control{};
    std::vector<Entry> entries;

    const Entry* entry(LPARAM key) const {
        return key > 0 && static_cast<std::size_t>(key) <= entries.size()
            ? &entries[static_cast<std::size_t>(key) - 1] : nullptr;
    }

    HTREEITEM add(HTREEITEM parent, const std::wstring& name, Entry value,
                  bool has_children = false) {
        entries.push_back(std::move(value));
        TVINSERTSTRUCTW item{};
        item.hParent = parent;
        item.hInsertAfter = TVI_LAST;
        item.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
        item.item.pszText = const_cast<wchar_t*>(name.c_str());
        item.item.lParam = static_cast<LPARAM>(entries.size());
        item.item.cChildren = has_children ? 1 : 0;
        const auto inserted = reinterpret_cast<HTREEITEM>(
            SendMessageW(control, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item)));
        if (!inserted) throw std::runtime_error("cannot add project tree entry");
        return inserted;
    }

    void clear() {
        TreeView_DeleteAllItems(control);
        entries.clear();
    }

    void show_archive(const bundle::VerifiedDebugSession& session) {
        clear();
        auto files = session.project_files;
        if (files.empty()) {
            for (const auto& source : session.view.sources) files.push_back("rtl/" + source.first);
        }
        const auto root = add(TVI_ROOT, L"Verified project snapshot", {{}, {}, true}, !files.empty());
        std::map<std::string, HTREEITEM> directories;
        for (const auto& name : files) {
            auto parent = root;
            std::size_t start = 0;
            for (auto slash = name.find('/'); slash != std::string::npos; slash = name.find('/', start)) {
                const auto key = name.substr(0, slash);
                auto [folder, inserted] = directories.emplace(key, nullptr);
                if (inserted) folder->second = add(parent, widen(name.substr(start, slash - start)),
                    {{}, {}, true}, true);
                parent = folder->second;
                start = slash + 1;
            }
            add(parent, widen(name.substr(start)), {name, {}, false});
        }
        TreeView_Expand(control, root, TVE_EXPAND);
        const auto rtl = directories.find("rtl");
        if (rtl != directories.end()) TreeView_Expand(control, rtl->second, TVE_EXPAND);
    }

    void show_local(const std::filesystem::path& input) {
        std::error_code error;
        const auto root = bundle::detail::canonical_directory(input, error);
        if (error || root.empty()) throw std::runtime_error("cannot open the selected project directory");
        clear();
        const auto item = add(TVI_ROOT, root.filename().empty() ? root.wstring() : root.filename().wstring(),
            {{}, root, true, false}, true);
        TreeView_Expand(control, item, TVE_EXPAND);
    }

    void populate(HTREEITEM item, LPARAM key) {
        const auto directory = entry(key);
        if (!directory || directory->populated) return;
        const auto path = directory->local;
        struct Child {
            std::filesystem::path name;
            bool directory;
        };
        std::vector<Child> children;
        for (const auto& child : std::filesystem::directory_iterator(
                 bundle::detail::windows_file_path(path))) {
            const auto attributes = GetFileAttributesW(child.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            children.push_back({child.path().filename(), (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
        }
        std::sort(children.begin(), children.end(), [](const auto& a, const auto& b) {
            if (a.directory != b.directory) return a.directory;
            const auto result = CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE);
            return result == CSTR_LESS_THAN || (result == CSTR_EQUAL && a.name < b.name);
        });
        entries[static_cast<std::size_t>(key) - 1].populated = true;
        for (const auto& child : children) {
            add(item, child.name.wstring(), {{}, path / child.name, child.directory, !child.directory},
                child.directory);
        }
        if (children.empty()) {
            TVITEMW update{};
            update.hItem = item;
            update.mask = TVIF_CHILDREN;
            SendMessageW(control, TVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&update));
        }
    }
};
