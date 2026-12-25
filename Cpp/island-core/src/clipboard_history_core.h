#pragma once

// 纯 C++23 剪贴板历史图片引用路径安全校验与规范化（零 Win32/WinRT 依赖）。
// 职责：
// 1. 保留备份导入恢复后的 clipboard_images/<file> 相对图片路径引用，防止二次写入丢失；
// 2. 严格拦截路径穿越（..）、绝对路径、盘符、控制字符及越界子目录；
// 3. 为纯图片剪贴板条目提供安全的默认预览文本。

#include <cstdint>
#include <string>
#include <string_view>

namespace island::clipboard_core {

inline constexpr size_t kMaxImagePathChars = 260;

inline bool isSpaceChar(uint32_t cp) noexcept {
  return cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' || cp == '\f' ||
         cp == '\v';
}

inline bool isControlChar(uint32_t cp) noexcept {
  return cp < 0x20u || cp == 0x7Fu;
}

inline bool asciiEqualsIgnoreCase(std::wstring_view a,
                                  std::wstring_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    uint32_t ca = static_cast<uint32_t>(a[i]);
    uint32_t cb = static_cast<uint32_t>(b[i]);
    if (ca >= 'A' && ca <= 'Z') ca += ('a' - 'A');
    if (cb >= 'A' && cb <= 'Z') cb += ('a' - 'A');
    if (ca != cb) return false;
  }
  return true;
}

inline bool asciiEqualsIgnoreCaseUtf8(std::string_view a,
                                      std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
    if (ca != cb) return false;
  }
  return true;
}

// 校验并规范化剪贴板图片相对路径，仅允许 `clipboard_images/<filename>` 或裸 `<filename>`，
// 非法路径（路径穿越、绝对路径、盘符、控制字符、非法字符）返回空字符串。
inline std::wstring normalizeClipboardImagePath(std::wstring_view raw) {
  size_t start = 0;
  size_t end = raw.size();
  while (start < end && isSpaceChar(static_cast<uint32_t>(raw[start]))) ++start;
  while (end > start && isSpaceChar(static_cast<uint32_t>(raw[end - 1]))) --end;
  if (start >= end) return {};
  std::wstring_view trimmed = raw.substr(start, end - start);
  if (trimmed.size() > kMaxImagePathChars) return {};

  std::wstring norm;
  norm.reserve(trimmed.size());
  for (wchar_t ch : trimmed) {
    const uint32_t cp = static_cast<uint32_t>(ch);
    if (isControlChar(cp) || cp == ':' || cp == '*' || cp == '?' ||
        cp == '"' || cp == '<' || cp == '>' || cp == '|') {
      return {};
    }
    norm.push_back(ch == L'\\' ? L'/' : ch);
  }
  if (norm.empty() || norm.front() == L'/' || norm.back() == L'/') return {};

  const size_t firstSlash = norm.find(L'/');
  std::wstring_view fileName;
  if (firstSlash == std::wstring::npos) {
    fileName = norm;
  } else {
    // 仅允许单层 clipboard_images/<filename>，禁止多层子目录或路径穿越
    if (norm.find(L'/', firstSlash + 1) != std::wstring::npos) return {};
    std::wstring_view dirPart(norm.data(), firstSlash);
    if (!asciiEqualsIgnoreCase(dirPart, L"clipboard_images")) return {};
    fileName = std::wstring_view(norm.data() + firstSlash + 1,
                                 norm.size() - firstSlash - 1);
  }

  if (fileName.empty() || fileName == L"." || fileName == L".." ||
      fileName.find(L"..") != std::wstring_view::npos) {
    return {};
  }
  return std::wstring(L"clipboard_images/") + std::wstring(fileName);
}

inline std::string normalizeClipboardImagePathUtf8(std::string_view raw) {
  size_t start = 0;
  size_t end = raw.size();
  while (start < end && isSpaceChar(static_cast<unsigned char>(raw[start]))) ++start;
  while (end > start && isSpaceChar(static_cast<unsigned char>(raw[end - 1]))) --end;
  if (start >= end) return {};
  std::string_view trimmed = raw.substr(start, end - start);
  if (trimmed.size() > kMaxImagePathChars) return {};

  std::string norm;
  norm.reserve(trimmed.size());
  for (unsigned char ch : trimmed) {
    if (isControlChar(ch) || ch == ':' || ch == '*' || ch == '?' ||
        ch == '"' || ch == '<' || ch == '>' || ch == '|') {
      return {};
    }
    norm.push_back(ch == '\\' ? '/' : static_cast<char>(ch));
  }
  if (norm.empty() || norm.front() == '/' || norm.back() == '/') return {};

  const size_t firstSlash = norm.find('/');
  std::string_view fileName;
  if (firstSlash == std::string::npos) {
    fileName = norm;
  } else {
    if (norm.find('/', firstSlash + 1) != std::string::npos) return {};
    std::string_view dirPart(norm.data(), firstSlash);
    if (!asciiEqualsIgnoreCaseUtf8(dirPart, "clipboard_images")) return {};
    fileName = std::string_view(norm.data() + firstSlash + 1,
                                norm.size() - firstSlash - 1);
  }

  if (fileName.empty() || fileName == "." || fileName == ".." ||
      fileName.find("..") != std::string_view::npos) {
    return {};
  }
  return std::string("clipboard_images/") + std::string(fileName);
}

inline bool isWhitespaceOnlyText(std::wstring_view text) noexcept {
  for (wchar_t ch : text) {
    if (!isSpaceChar(static_cast<uint32_t>(ch))) return false;
  }
  return true;
}

inline bool hasUsableClipboardEntryContent(std::wstring_view text,
                                           std::wstring_view imagePath) noexcept {
  return !isWhitespaceOnlyText(text) || !imagePath.empty();
}

} // namespace island::clipboard_core
