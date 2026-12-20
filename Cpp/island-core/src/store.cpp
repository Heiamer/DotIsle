#include "store.h"
#include <fstream>
#include <set>

namespace island {
winrt::hstring readJson(const Path& path) {
    const auto length = std::filesystem::file_size(path);
    require(length && length <= 16 * 1024 * 1024, L"数据文件大小异常");
    std::ifstream stream(path, std::ios::binary);
    std::string bytes(static_cast<size_t>(length), '\0');
    require(!!stream.read(bytes.data(), static_cast<std::streamsize>(length)), L"读取数据文件失败");
    return winrt::to_hstring(std::string_view(bytes).substr(bytes.starts_with("\xef\xbb\xbf") ? 3 : 0));
}

void saveJson(const Path& path, const IJsonValue& value) {
    if (path.empty()) return;
    auto bytes = winrt::to_string(value.Stringify());
    require(bytes.size() <= 16 * 1024 * 1024, L"数据文件过大");
    std::filesystem::create_directories(path.parent_path());
    auto temp = path.parent_path() / uniqueId(L".dotisle-");
    {
        UniqueHandle file(
            CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(file), L"无法创建临时文件");
        DWORD written{};
        if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size() || !FlushFileBuffers(file.get())) {
            file.reset();
            DeleteFileW(temp.c_str());
            throw L"保存数据失败";
        }
    }
    constexpr int kMaxReplaceRetries = 8;
    bool moved = false;
    for (int attempt = 0; attempt <= kMaxReplaceRetries; ++attempt) {
        if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        const DWORD err = GetLastError();
        if ((err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION) && attempt < kMaxReplaceRetries) {
            Sleep(static_cast<DWORD>(10 * (attempt + 1)));
            continue;
        }
        break;
    }
    if (!moved) {
        DeleteFileW(temp.c_str());
        throw L"无法替换数据文件，原文件已保留";
    }
}

void Document::load(const Path& file, unsigned capacity, void (*validate)(const Object&)) {
    path = file;
    try {
        if (file.empty() || !std::filesystem::exists(file)) return;
        auto next = Array::Parse(readJson(file));
        require(next.Size() <= capacity, L"记录过多");
        std::set<Text> ids;
        for (auto item : next) {
            auto obj = item.GetObject();
            auto id = field(obj, L"id");
            require(!id.empty() && validId(id) && ids.insert(id).second, L"标识无效");
            validate(obj);
        }
        items = next;
    } catch (...) {
        error = file.filename().wstring() + L" 读取失败，原文件已保留";
    }
}

void Document::commit(const Array& next) {
    require(error.empty(), L"数据损坏，原文件已保留");
    saveJson(path, next);
    items = next;
}
} // namespace island
