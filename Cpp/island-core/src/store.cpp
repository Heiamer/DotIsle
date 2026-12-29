#include "store.h"
#include "settings_merge.h"
#include "utf8_util.h"
#include <fstream>
#include <set>

namespace island {
winrt::hstring readJson(const Path& path) {
    const auto length = std::filesystem::file_size(path);
    require(length && length<=16*1024*1024,L"数据文件大小异常");
    std::ifstream stream(path,std::ios::binary);
    std::string bytes(static_cast<size_t>(length),'\0');
    require(!!stream.read(bytes.data(),static_cast<std::streamsize>(length)),L"读取数据文件失败");
    const auto cleaned = settings_merge::stripUtf8Bom(bytes);
    const auto wide = island::utf8::utf8ToWideStrict(cleaned);
    require(wide.has_value(), L"配置文件包含非法 UTF-8 字节，原文件已保留");
    return winrt::hstring(*wide);
}

void saveJson(const Path& path,const IJsonValue& value) {
    if (path.empty()) return;
    auto bytes = winrt::to_string(value.Stringify());
    require(bytes.size()<=16*1024*1024,L"数据文件过大");
    std::filesystem::create_directories(path.parent_path());
    auto temp = path.parent_path()/uniqueId(L".dotisle-");
    {
        Handle file(CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        require(file.value!=INVALID_HANDLE_VALUE,L"无法创建临时文件");
        DWORD written{};
        if (!WriteFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) || written!=bytes.size() || !FlushFileBuffers(file.value)) {
            CloseHandle(file.value);
            file.value = nullptr;
            DeleteFileW(temp.c_str());
            throw L"保存数据失败";
        }
    }
    if (!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw L"无法替换数据文件，原文件已保留";
    }
}

void Document::load(const Path& file,unsigned capacity,void (*validate)(const Object&)) {
    path = file;
    error.clear();
    try {
        if (file.empty() || !std::filesystem::exists(file)) {
            items = Array{};
            ++revision;
            return;
        }
        auto next = Array::Parse(readJson(file));
        require(next.Size()<=capacity,L"记录过多");
        std::set<Text> ids;
        for (auto item : next) {
            auto obj = item.GetObject();
            auto id = field(obj,L"id");
            require(!id.empty() && validId(id) && ids.insert(id).second,L"标识无效");
            validate(obj);
        }
        items = next;
        ++revision;
    } catch (...) {
        items = Array{};
        error = file.filename().wstring()+L" 读取失败，原文件已保留";
        ++revision;
    }
}

void Document::commit(const Array& next) {
    require(error.empty(),L"数据损坏，原文件已保留");
    saveJson(path,next);
    items = next;
    ++revision;
}
}
