#include "config_backup.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <set>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace island::backup {
namespace {

namespace fs = std::filesystem;

std::string toLowerAscii(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (unsigned char ch : input) {
    if (ch >= 'A' && ch <= 'Z') {
      out.push_back(static_cast<char>(ch - 'A' + 'a'));
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
  return out;
}

bool isSafeExternalBackupPath(const fs::path &path, BackupError &error) {
  if (path.empty()) {
    error = {"INVALID_PATH", "目标文件路径为空", "Backup file path is empty"};
    return false;
  }
  const auto w = path.wstring();
  if (w.size() > 1024) {
    error = {"INVALID_PATH", "文件路径过长", "Backup file path is too long"};
    return false;
  }
  if (w.starts_with(L"\\\\") || w.starts_with(L"//")) {
    error = {"UNSAFE_PATH", "禁止使用网络 UNC 或设备路径",
             "UNC or device paths are not permitted"};
    return false;
  }
  for (wchar_t ch : w) {
    if (ch < 0x20 || ch == 0x7F) {
      error = {"UNSAFE_PATH", "文件路径包含非法控制字符",
               "Path contains control characters"};
      return false;
    }
  }
  for (const auto &part : path) {
    if (part == L"..") {
      error = {"UNSAFE_PATH", "文件路径禁止包含 .. 穿越片段",
               "Path traversal is not permitted"};
      return false;
    }
  }
  // 仅允许 .json 扩展名，防止覆盖可执行文件或系统配置
  std::wstring ext = path.extension().wstring();
  for (auto &ch : ext)
    ch = static_cast<wchar_t>(towlower(ch));
  if (ext != L".json") {
    error = {"UNSAFE_EXTENSION", "备份文件扩展名必须为 .json",
             "Backup file must use .json extension"};
    return false;
  }
  // 拦截 Windows 保留设备名（CON/NUL/PRN/AUX/COM1..9/LPT1..9）
  std::wstring stem = path.stem().wstring();
  for (auto &ch : stem)
    ch = static_cast<wchar_t>(towlower(ch));
  if (stem == L"con" || stem == L"prn" || stem == L"aux" || stem == L"nul" ||
      (stem.size() == 4 && (stem.starts_with(L"com") || stem.starts_with(L"lpt")) &&
       stem[3] >= L'1' && stem[3] <= L'9')) {
    error = {"UNSAFE_PATH", "禁止使用系统保留设备文件名",
             "Reserved device filenames are not permitted"};
    return false;
  }
  std::error_code ec;
  const auto st = fs::symlink_status(path, ec);
  if (!ec && fs::is_symlink(st)) {
    error = {"SYMLINK_REJECTED", "禁止读写符号链接文件",
             "Symlink backup files are not permitted"};
    return false;
  }
#ifdef _WIN32
  const DWORD attrs = GetFileAttributesW(path.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES &&
      (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    error = {"SYMLINK_REJECTED", "禁止读写重解析点或符号链接",
             "Reparse points are not permitted"};
    return false;
  }
#endif
  return true;
}

enum class ReadFileStatus {
  Ok,
  NotFound,
  Failed,
};

struct ReadFileResult {
  ReadFileStatus status = ReadFileStatus::Failed;
  std::string bytes;
  BackupError error;
};

ReadFileResult readFileWithStatus(const fs::path &path,
                                  bool allowEmpty = false) {
  ReadFileResult res;
  std::error_code ec;
  const auto st = fs::symlink_status(path, ec);
  if (ec) {
    if (ec == std::errc::no_such_file_or_directory) {
      res.status = ReadFileStatus::NotFound;
      res.error = {"FILE_NOT_FOUND", "找不到指定的配置文件",
                   "Configuration file not found"};
      return res;
    }
    res.status = ReadFileStatus::Failed;
    res.error = {"IO_READ_FAILED", "无法检查配置文件状态",
                 "Failed to stat configuration file"};
    return res;
  }
  if (!fs::exists(st)) {
    res.status = ReadFileStatus::NotFound;
    res.error = {"FILE_NOT_FOUND", "找不到指定的配置文件",
                 "Configuration file not found"};
    return res;
  }
  if (fs::is_symlink(st) || !fs::is_regular_file(st)) {
    res.status = ReadFileStatus::Failed;
    res.error = {"UNSAFE_PATH", "目标不是普通文件或为符号链接",
                 "Target is not a regular file or is a symlink"};
    return res;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    res.status = ReadFileStatus::Failed;
    res.error = {"IO_READ_FAILED", "无法打开配置文件",
                 "Failed to open configuration file"};
    return res;
  }
  // 直接按 kMaxBackupBytes + 1 限额读取，消除 file_size 与 read 之间的 TOCTOU
  std::string buf(kMaxBackupBytes + 1, '\0');
  in.read(buf.data(), static_cast<std::streamsize>(kMaxBackupBytes + 1));
  if (in.bad()) {
    res.status = ReadFileStatus::Failed;
    res.error = {"IO_READ_FAILED", "读取配置文件失败",
                 "Failed to read configuration file"};
    return res;
  }
  const auto got = static_cast<std::size_t>(in.gcount());
  if (got == 0 && !allowEmpty) {
    res.status = ReadFileStatus::Failed;
    res.error = {"EMPTY_FILE", "备份文件为空", "Backup file is empty"};
    return res;
  }
  if (got > kMaxBackupBytes) {
    res.status = ReadFileStatus::Failed;
    res.error = {"FILE_TOO_LARGE", "备份文件超过 16 MB 上限",
                 "Backup file exceeds 16 MB limit"};
    return res;
  }
  buf.resize(got);
  res.status = ReadFileStatus::Ok;
  res.bytes = std::move(buf);
  return res;
}

bool readFileBytes(const fs::path &path, std::string &out, BackupError &error,
                   bool allowEmpty = false) {
  out.clear();
  auto res = readFileWithStatus(path, allowEmpty);
  if (res.status != ReadFileStatus::Ok) {
    error = std::move(res.error);
    return false;
  }
  out = std::move(res.bytes);
  return true;
}

std::string randomHex(std::size_t bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::random_device rd;
  std::string out;
  out.reserve(bytes * 2);
  for (std::size_t i = 0; i < bytes; ++i) {
    const auto v = static_cast<unsigned int>(rd()) & 0xFFu;
    out.push_back(kHex[(v >> 4) & 0x0Fu]);
    out.push_back(kHex[v & 0x0Fu]);
  }
  return out;
}

std::string formatTimestampForFilename() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#ifdef _WIN32
  gmtime_s(&utc, &tt);
#else
  gmtime_r(&tt, &utc);
#endif
  char buf[80]{};
  std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d",
                utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
                utc.tm_min, utc.tm_sec);
  return std::string(buf) + "-" + randomHex(3);
}

// ---- Strict RFC-8259 JSON Parser
// -------------------------------------------------------

class JsonParser {
public:
  explicit JsonParser(std::string_view src) : src_(src) {}

  bool parse(JsonValue &out, std::string &err) {
    skipWs();
    if (pos_ >= src_.size()) {
      err = "empty JSON document";
      return false;
    }
    if (!parseValue(out, err, 0)) {
      return false;
    }
    skipWs();
    if (pos_ != src_.size()) {
      err = "trailing characters after JSON value";
      return false;
    }
    return true;
  }

private:
  static constexpr int kMaxDepth = 64;
  static constexpr std::size_t kMaxNodes = 200000;
  std::string_view src_;
  std::size_t pos_ = 0;
  std::size_t nodeCount_ = 0;

  void skipWs() {
    while (pos_ < src_.size()) {
      const char c = src_[pos_];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  bool parseValue(JsonValue &out, std::string &err, int depth) {
    if (depth > kMaxDepth) {
      err = "JSON nesting too deep";
      return false;
    }
    if (++nodeCount_ > kMaxNodes) {
      err = "JSON node count exceeds safety limit";
      return false;
    }
    skipWs();
    if (pos_ >= src_.size()) {
      err = "unexpected end of JSON";
      return false;
    }
    const char c = src_[pos_];
    if (c == '{')
      return parseObject(out, err, depth + 1);
    if (c == '[')
      return parseArray(out, err, depth + 1);
    if (c == '"') {
      std::string s;
      if (!parseString(s, err))
        return false;
      out = JsonValue(std::move(s));
      return true;
    }
    if (c == 't')
      return parseLiteral("true", JsonValue(true), out, err);
    if (c == 'f')
      return parseLiteral("false", JsonValue(false), out, err);
    if (c == 'n')
      return parseLiteral("null", JsonValue(nullptr), out, err);
    if (c == '-' || (c >= '0' && c <= '9'))
      return parseNumber(out, err);
    err = "unexpected JSON token";
    return false;
  }

  bool parseLiteral(std::string_view lit, JsonValue val, JsonValue &out,
                    std::string &err) {
    if (src_.substr(pos_, lit.size()) != lit) {
      err = "invalid JSON literal";
      return false;
    }
    pos_ += lit.size();
    out = std::move(val);
    return true;
  }

  static void appendUtf8(std::string &out, uint32_t cp) {
    if (cp <= 0x7Fu) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
      out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
      out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
      out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
      out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
      out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
      out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
  }

  bool parseHex4(uint32_t &out) {
    if (pos_ + 4 > src_.size())
      return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = src_[pos_++];
      v <<= 4;
      if (c >= '0' && c <= '9')
        v |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f')
        v |= static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        v |= static_cast<uint32_t>(c - 'A' + 10);
      else
        return false;
    }
    out = v;
    return true;
  }

  bool parseString(std::string &out, std::string &err) {
    if (pos_ >= src_.size() || src_[pos_] != '"') {
      err = "expected '\"'";
      return false;
    }
    ++pos_;
    out.clear();
    while (pos_ < src_.size()) {
      const unsigned char ch = static_cast<unsigned char>(src_[pos_++]);
      if (ch == '"') {
        return true;
      }
      if (ch < 0x20u) {
        err = "unescaped control character in JSON string";
        return false;
      }
      if (ch != '\\') {
        out.push_back(static_cast<char>(ch));
        continue;
      }
      if (pos_ >= src_.size()) {
        err = "unterminated escape in JSON string";
        return false;
      }
      const char esc = src_[pos_++];
      switch (esc) {
      case '"':
        out.push_back('"');
        break;
      case '\\':
        out.push_back('\\');
        break;
      case '/':
        out.push_back('/');
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'u': {
        uint32_t cp = 0;
        if (!parseHex4(cp)) {
          err = "invalid \\uXXXX escape";
          return false;
        }
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
          if (pos_ + 2 > src_.size() || src_[pos_] != '\\' ||
              src_[pos_ + 1] != 'u') {
            err = "unpaired high surrogate";
            return false;
          }
          pos_ += 2;
          uint32_t low = 0;
          if (!parseHex4(low) || low < 0xDC00u || low > 0xDFFFu) {
            err = "invalid low surrogate";
            return false;
          }
          cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
          err = "unpaired low surrogate";
          return false;
        }
        appendUtf8(out, cp);
        break;
      }
      default:
        err = "invalid escape sequence";
        return false;
      }
    }
    err = "unterminated JSON string";
    return false;
  }

  bool parseNumber(JsonValue &out, std::string &err) {
    const std::size_t start = pos_;
    if (pos_ < src_.size() && src_[pos_] == '-')
      ++pos_;
    if (pos_ >= src_.size()) {
      err = "incomplete JSON number";
      return false;
    }
    if (src_[pos_] == '0') {
      ++pos_;
    } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
      while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
        ++pos_;
    } else {
      err = "invalid JSON number";
      return false;
    }
    if (pos_ < src_.size() && src_[pos_] == '.') {
      ++pos_;
      if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
        err = "invalid fraction in JSON number";
        return false;
      }
      while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
        ++pos_;
    }
    if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-'))
        ++pos_;
      if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
        err = "invalid exponent in JSON number";
        return false;
      }
      while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
        ++pos_;
    }
    double value = 0.0;
    const auto res =
        std::from_chars(src_.data() + start, src_.data() + pos_, value);
    if (res.ec != std::errc{} || res.ptr != src_.data() + pos_ ||
        !std::isfinite(value)) {
      err = "number out of range";
      return false;
    }
    out = JsonValue(value);
    return true;
  }

  bool parseArray(JsonValue &out, std::string &err, int depth) {
    ++pos_; // '['
    JsonValue::Array arr;
    skipWs();
    if (pos_ < src_.size() && src_[pos_] == ']') {
      ++pos_;
      out = JsonValue(std::move(arr));
      return true;
    }
    while (true) {
      JsonValue elem;
      if (!parseValue(elem, err, depth))
        return false;
      arr.push_back(std::move(elem));
      skipWs();
      if (pos_ >= src_.size()) {
        err = "unterminated JSON array";
        return false;
      }
      if (src_[pos_] == ']') {
        ++pos_;
        out = JsonValue(std::move(arr));
        return true;
      }
      if (src_[pos_] != ',') {
        err = "expected ',' or ']' in JSON array";
        return false;
      }
      ++pos_;
    }
  }

  bool parseObject(JsonValue &out, std::string &err, int depth) {
    ++pos_; // '{'
    JsonValue::Object obj;
    skipWs();
    if (pos_ < src_.size() && src_[pos_] == '}') {
      ++pos_;
      out = JsonValue(std::move(obj));
      return true;
    }
    while (true) {
      skipWs();
      std::string key;
      if (!parseString(key, err))
        return false;
      skipWs();
      if (pos_ >= src_.size() || src_[pos_] != ':') {
        err = "expected ':' after object key";
        return false;
      }
      ++pos_;
      JsonValue val;
      if (!parseValue(val, err, depth))
        return false;
      obj[std::move(key)] = std::move(val);
      skipWs();
      if (pos_ >= src_.size()) {
        err = "unterminated JSON object";
        return false;
      }
      if (src_[pos_] == '}') {
        ++pos_;
        out = JsonValue(std::move(obj));
        return true;
      }
      if (src_[pos_] != ',') {
        err = "expected ',' or '}' in JSON object";
        return false;
      }
      ++pos_;
    }
  }
};

// ---- JSON Serializer
// -------------------------------------------------------------------

void appendEscapedString(std::string &out, std::string_view s) {
  out.push_back('"');
  for (unsigned char ch : s) {
    switch (ch) {
    case '"':
      out.append("\\\"");
      break;
    case '\\':
      out.append("\\\\");
      break;
    case '\b':
      out.append("\\b");
      break;
    case '\f':
      out.append("\\f");
      break;
    case '\n':
      out.append("\\n");
      break;
    case '\r':
      out.append("\\r");
      break;
    case '\t':
      out.append("\\t");
      break;
    default:
      if (ch < 0x20u) {
        char buf[8]{};
        std::snprintf(buf, sizeof(buf), "\\u%04x",
                      static_cast<unsigned int>(ch));
        out.append(buf);
      } else {
        out.push_back(static_cast<char>(ch));
      }
      break;
    }
  }
  out.push_back('"');
}

void appendNumber(std::string &out, double value) {
  if (!std::isfinite(value)) {
    out.append("null");
    return;
  }
  if (value == 0.0) {
    out.push_back('0');
    return;
  }
  if (value == std::trunc(value) && std::abs(value) < 9007199254740992.0) {
    const auto iv = static_cast<int64_t>(value);
    char buf[32]{};
    const auto res = std::to_chars(buf, buf + sizeof(buf), iv);
    out.append(buf, res.ptr);
    return;
  }
  // Canonical IEEE-754 shortest round-trip decimal (RFC 8785 / ES6 rule),
  // byte-identical with Go appendCanonicalFloat.
  char buf[64]{};
  const auto res = std::to_chars(buf, buf + sizeof(buf), value,
                                 std::chars_format::scientific);
  std::string_view sci;
  if (res.ec == std::errc{}) {
    sci = std::string_view(buf, static_cast<std::size_t>(res.ptr - buf));
  } else {
    const int n = std::snprintf(buf, sizeof(buf), "%.17e", value);
    sci = std::string_view(buf, n > 0 ? static_cast<std::size_t>(n) : 0u);
  }
  bool neg = false;
  if (!sci.empty() && sci[0] == '-') {
    neg = true;
    sci.remove_prefix(1);
  }
  const auto ePos = sci.find('e');
  if (ePos == std::string_view::npos) {
    if (neg)
      out.push_back('-');
    out.append(sci);
    return;
  }
  const std::string_view mant = sci.substr(0, ePos);
  std::string_view expStr = sci.substr(ePos + 1);
  if (!expStr.empty() && expStr[0] == '+') {
    expStr.remove_prefix(1);
  }
  int exp = 0;
  std::from_chars(expStr.data(), expStr.data() + expStr.size(), exp);

  std::string digits;
  digits.reserve(mant.size());
  for (char ch : mant) {
    if (ch >= '0' && ch <= '9') {
      digits.push_back(ch);
    }
  }
  while (digits.size() > 1 && digits.back() == '0') {
    digits.pop_back();
  }
  if (digits.empty()) {
    out.push_back('0');
    return;
  }
  if (neg) {
    out.push_back('-');
  }
  const int k = static_cast<int>(digits.size());
  const int n = exp + 1;
  if (exp >= -6 && exp < 21) {
    if (k <= n) {
      out.append(digits);
      out.append(static_cast<std::size_t>(n - k), '0');
    } else if (n > 0) {
      out.append(digits.data(), static_cast<std::size_t>(n));
      out.push_back('.');
      out.append(digits.data() + n, static_cast<std::size_t>(k - n));
    } else {
      out.append("0.");
      out.append(static_cast<std::size_t>(-n), '0');
      out.append(digits);
    }
  } else {
    out.push_back(digits[0]);
    if (k > 1) {
      out.push_back('.');
      out.append(digits.data() + 1, static_cast<std::size_t>(k - 1));
    }
    out.push_back('e');
    out.push_back(exp >= 0 ? '+' : '-');
    const int absExp = exp >= 0 ? exp : -exp;
    char ebuf[16]{};
    const auto eres = std::to_chars(ebuf, ebuf + sizeof(ebuf), absExp);
    out.append(ebuf, eres.ptr);
  }
}

void serializeJsonImpl(const JsonValue &value, std::string &out, bool pretty,
                       int indent) {
  if (value.isNull()) {
    out.append("null");
    return;
  }
  if (value.isBool()) {
    out.append(value.asBool() ? "true" : "false");
    return;
  }
  if (value.isNumber()) {
    appendNumber(out, value.asNumber());
    return;
  }
  if (value.isString()) {
    appendEscapedString(out, value.asString());
    return;
  }
  if (value.isArray()) {
    const auto &arr = value.asArray();
    if (arr.empty()) {
      out.append("[]");
      return;
    }
    out.push_back('[');
    for (std::size_t i = 0; i < arr.size(); ++i) {
      if (i > 0)
        out.push_back(',');
      if (pretty) {
        out.push_back('\n');
        out.append(static_cast<std::size_t>(indent + 2), ' ');
      }
      serializeJsonImpl(arr[i], out, pretty, indent + 2);
    }
    if (pretty) {
      out.push_back('\n');
      out.append(static_cast<std::size_t>(indent), ' ');
    }
    out.push_back(']');
    return;
  }
  const auto &obj = value.asObject();
  if (obj.empty()) {
    out.append("{}");
    return;
  }
  out.push_back('{');
  bool first = true;
  for (const auto &[k, v] : obj) {
    if (!first)
      out.push_back(',');
    first = false;
    if (pretty) {
      out.push_back('\n');
      out.append(static_cast<std::size_t>(indent + 2), ' ');
    }
    appendEscapedString(out, k);
    out.push_back(':');
    if (pretty)
      out.push_back(' ');
    serializeJsonImpl(v, out, pretty, indent + 2);
  }
  if (pretty) {
    out.push_back('\n');
    out.append(static_cast<std::size_t>(indent), ' ');
  }
  out.push_back('}');
}

// ---- SHA-256 (FIPS 180-4)
// --------------------------------------------------------------

class Sha256 {
public:
  void update(const uint8_t *data, std::size_t len) {
    for (std::size_t i = 0; i < len; ++i) {
      buf_[bufLen_++] = data[i];
      if (bufLen_ == 64) {
        transform(buf_.data());
        bitLen_ += 512;
        bufLen_ = 0;
      }
    }
  }

  std::array<uint8_t, 32> finalize() {
    bitLen_ += static_cast<uint64_t>(bufLen_) * 8u;
    buf_[bufLen_++] = 0x80u;
    if (bufLen_ > 56) {
      while (bufLen_ < 64)
        buf_[bufLen_++] = 0;
      transform(buf_.data());
      bufLen_ = 0;
    }
    while (bufLen_ < 56)
      buf_[bufLen_++] = 0;
    for (int i = 7; i >= 0; --i) {
      buf_[bufLen_++] = static_cast<uint8_t>((bitLen_ >> (i * 8)) & 0xFFu);
    }
    transform(buf_.data());

    std::array<uint8_t, 32> digest{};
    for (std::size_t i = 0; i < 8; ++i) {
      digest[i * 4 + 0] = static_cast<uint8_t>((state_[i] >> 24) & 0xFFu);
      digest[i * 4 + 1] = static_cast<uint8_t>((state_[i] >> 16) & 0xFFu);
      digest[i * 4 + 2] = static_cast<uint8_t>((state_[i] >> 8) & 0xFFu);
      digest[i * 4 + 3] = static_cast<uint8_t>(state_[i] & 0xFFu);
    }
    return digest;
  }

private:
  static inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
  }

  void transform(const uint8_t block[64]) {
    static constexpr uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
        0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
        0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
        0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
        0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
        0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
        0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
        0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
        0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffa,  0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
             (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 =
          rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 =
          rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t t1 = h + s1 + ch + k[i] + w[i];
      const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }

  uint32_t state_[8]{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                     0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  std::array<uint8_t, 64> buf_{};
  std::size_t bufLen_ = 0;
  uint64_t bitLen_ = 0;
};

// Creates a rollback backup snapshot before mutating settings.json.
// If existing settings.json is valid JSON, writes a sanitized backup bundle to
// backups/auto-backup-*.json. If existing settings.json is corrupted, never
// overwrites it with a fake valid backup; instead preserves an exact byte copy
// in backups/corrupted-settings-*.json so the user never loses original bytes.
fs::path createRollbackSnapshot(const fs::path &dataDir,
                                const fs::path &settingsPath) {
  std::error_code ec;
  if (dataDir.empty() || !fs::exists(settingsPath, ec) || ec) {
    return {};
  }
  BackupError readErr;
  std::string raw;
  if (!readFileBytes(settingsPath, raw, readErr)) {
    return {};
  }
  const auto backupDir = dataDir / "backups";
  const auto stamp = formatTimestampForFilename();

  JsonValue parsed;
  std::string parseErr;
  if (parseJsonStrict(raw, parsed, &parseErr) && parsed.isObject()) {
    auto exported = exportConfigBackup(
        dataDir, backupDir / ("auto-backup-" + stamp + ".json"), &parsed);
    if (exported.success) {
      return exported.outputPath;
    }
    return {};
  }

  // Existing settings.json is corrupted: preserve exact raw bytes without
  // altering them.
  const auto corruptedCopy =
      backupDir / ("corrupted-settings-" + stamp + ".json");
  BackupError writeErr;
  if (atomicWriteFile(corruptedCopy, raw, writeErr)) {
    return corruptedCopy;
  }
  return {};
}

std::string normalizeLanguage(std::string_view lang) {
  const auto lower = toLowerAscii(lang);
  if (lower == "en" || lower == "en-us" || lower == "en_us") {
    return "en-US";
  }
  return "zh-CN";
}

bool isSafeRelativeSubpath(std::string_view rel) {
  if (rel.empty() || rel.size() > 260) {
    return false;
  }
  if (rel[0] == '/' || rel[0] == '\\') {
    return false;
  }
  if (rel.size() >= 2 && rel[1] == ':') {
    return false;
  }
  for (unsigned char ch : rel) {
    if (ch < 0x20u || ch == 0x7Fu || ch == ':' || ch == '*' || ch == '?' ||
        ch == '"' || ch == '<' || ch == '>' || ch == '|') {
      return false;
    }
  }
  std::size_t pos = 0;
  while (pos < rel.size()) {
    const std::size_t next = rel.find_first_of("/\\", pos);
    const std::string_view seg = (next == std::string_view::npos)
                                     ? rel.substr(pos)
                                     : rel.substr(pos, next - pos);
    if (seg.empty() || seg == "." || seg == "..") {
      return false;
    }
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }
  return true;
}

std::string normalizeForwardSlashes(std::string_view input) {
  std::string out(input);
  for (char &ch : out) {
    if (ch == '\\') {
      ch = '/';
    }
  }
  return out;
}

bool isAllowedImageExtension(const fs::path &p) {
  std::string ext = toLowerAscii(p.extension().string());
  return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
         ext == ".bmp" || ext == ".gif";
}

std::string detectImageMimeFromMagic(std::string_view bytes) {
  if (bytes.size() >= 8 &&
      static_cast<unsigned char>(bytes[0]) == 0x89u && bytes[1] == 'P' &&
      bytes[2] == 'N' && bytes[3] == 'G' &&
      static_cast<unsigned char>(bytes[4]) == 0x0Du &&
      static_cast<unsigned char>(bytes[5]) == 0x0Au &&
      static_cast<unsigned char>(bytes[6]) == 0x1Au &&
      static_cast<unsigned char>(bytes[7]) == 0x0Au) {
    return "image/png";
  }
  if (bytes.size() >= 3 &&
      static_cast<unsigned char>(bytes[0]) == 0xFFu &&
      static_cast<unsigned char>(bytes[1]) == 0xD8u &&
      static_cast<unsigned char>(bytes[2]) == 0xFFu) {
    return "image/jpeg";
  }
  if (bytes.size() >= 6 &&
      (bytes.substr(0, 6) == "GIF87a" || bytes.substr(0, 6) == "GIF89a")) {
    return "image/gif";
  }
  if (bytes.size() >= 2 && bytes[0] == 'B' && bytes[1] == 'M') {
    return "image/bmp";
  }
  if (bytes.size() >= 12 && bytes.substr(0, 4) == "RIFF" &&
      bytes.substr(8, 4) == "WEBP") {
    return "image/webp";
  }
  return {};
}

bool isSymlinkOrReparse(const fs::path &path) {
  std::error_code ec;
  const auto st = fs::symlink_status(path, ec);
  if (!ec && fs::is_symlink(st)) {
    return true;
  }
#ifdef _WIN32
  const DWORD attrs = GetFileAttributesW(path.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES &&
      (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    return true;
  }
#endif
  return false;
}

bool isHardlinkedFile(const fs::path &path) {
#ifdef _WIN32
  HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return false;
  }
  BY_HANDLE_FILE_INFORMATION info{};
  const BOOL ok = GetFileInformationByHandle(h, &info);
  CloseHandle(h);
  if (ok && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
      info.nNumberOfLinks > 1) {
    return true;
  }
  return false;
#else
  struct stat st{};
  if (::lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
      st.st_nlink > 1) {
    return true;
  }
  return false;
#endif
}

std::optional<std::string> getFinalResolvedPath(const fs::path &path) {
#ifdef _WIN32
  HANDLE h = CreateFileW(path.c_str(), 0,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
  DWORD len = GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
  if (len == 0) {
    CloseHandle(h);
    return std::nullopt;
  }
  std::wstring buf(len, L'\0');
  DWORD got = GetFinalPathNameByHandleW(h, buf.data(), len, FILE_NAME_NORMALIZED);
  CloseHandle(h);
  if (got == 0 || got >= len) {
    return std::nullopt;
  }
  buf.resize(got);
  // Convert to lowercase forward-slash UTF-8 for case-insensitive Windows prefix compare
  int u8len = WideCharToMultiByte(CP_UTF8, 0, buf.data(),
                                  static_cast<int>(buf.size()), nullptr, 0,
                                  nullptr, nullptr);
  if (u8len <= 0) {
    return std::nullopt;
  }
  std::string out(static_cast<std::size_t>(u8len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, buf.data(), static_cast<int>(buf.size()),
                      out.data(), u8len, nullptr, nullptr);
  return toLowerAscii(normalizeForwardSlashes(out));
#else
  std::error_code ec;
  const auto canon = fs::canonical(path, ec);
  if (ec) {
    return std::nullopt;
  }
  return normalizeForwardSlashes(canon.string());
#endif
}

bool isResolvedPathContained(const std::string &baseResolved,
                             const std::string &targetResolved) {
  if (targetResolved == baseResolved) {
    return true;
  }
  if (targetResolved.size() <= baseResolved.size()) {
    return false;
  }
  if (targetResolved.compare(0, baseResolved.size(), baseResolved) != 0) {
    return false;
  }
  return baseResolved.back() == '/' ||
         targetResolved[baseResolved.size()] == '/';
}

bool readRawFileLimited(const fs::path &path, std::size_t maxBytes,
                        std::string &out) {
  out.clear();
  if (isSymlinkOrReparse(path) || isHardlinkedFile(path)) {
    return false;
  }
  std::error_code ec;
  const auto st = fs::symlink_status(path, ec);
  if (ec || !fs::exists(st) || !fs::is_regular_file(st)) {
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  std::string buf(maxBytes + 1, '\0');
  in.read(buf.data(), static_cast<std::streamsize>(maxBytes + 1));
  if (in.bad()) {
    return false;
  }
  const auto got = static_cast<std::size_t>(in.gcount());
  if (got == 0 || got > maxBytes) {
    return false;
  }
  buf.resize(got);
  out = std::move(buf);
  return true;
}

bool isLocalLogOrCachePath(std::string_view value) {
  if (value.size() < 5) {
    return false;
  }
  const auto lower = toLowerAscii(value);
  const bool looksLikePath =
      (lower.find('\\') != std::string::npos ||
       lower.find('/') != std::string::npos);
  if (!looksLikePath) {
    return false;
  }
  if (lower.ends_with(".log") || lower.ends_with(".tmp") ||
      lower.ends_with(".dmp")) {
    return true;
  }
  static constexpr std::string_view kPathMarkers[] = {
      "\\temp\\",       "/temp/",        "/tmp/",         "\\tmp\\",
      "\\cache\\",      "/cache/",       "\\caches\\",    "/caches/",
      "\\logs\\",       "/logs/",        "appdata\\local\\temp",
      "appdata/local/temp"};
  for (const auto marker : kPathMarkers) {
    if (lower.find(marker) != std::string::npos) {
      return true;
    }
  }
  return false;
}

bool isAllowedKeyForStructuredArray(std::string_view arrayName,
                                    std::string_view key) {
  const auto arrLower = toLowerAscii(arrayName);
  const auto keyLower = toLowerAscii(key);
  if (arrLower == "aiquotasources") {
    static const std::set<std::string> kAllow = {
        "id",       "name",    "label",   "provider", "site",
        "agent",    "enabled", "endpoint", "baseurl",  "url",
        "currency", "model",   "fivehour", "weekly",   "refreshminutes"};
    return kAllow.contains(keyLower);
  }
  if (arrLower == "calendarsources") {
    static const std::set<std::string> kAllow = {
        "id", "name", "label", "provider", "kind", "username",
        "enabled", "url", "color", "refreshminutes", "leadminutes"};
    return kAllow.contains(keyLower);
  }
  if (arrLower == "mailaccounts") {
    static const std::set<std::string> kAllow = {
        "id",       "name",     "label",    "provider", "enabled",
        "host",     "imaphost", "server",   "port",     "imapport",
        "usetls",   "folder",   "mailbox",  "address",  "email",
        "username"};
    return kAllow.contains(keyLower);
  }
  return true;
}

bool isStructuredAllowlistArray(std::string_view key) {
  const auto lower = toLowerAscii(key);
  return lower == "aiquotasources" || lower == "calendarsources" ||
         lower == "mailaccounts";
}

std::string classifyStrippedKeyPath(std::string_view keyPath) {
  const auto lower = toLowerAscii(keyPath);
  if (lower.find("mail") != std::string::npos ||
      lower.find("imap") != std::string::npos ||
      lower.find("smtp") != std::string::npos ||
      lower.find("authcode") != std::string::npos ||
      lower.find("auth_code") != std::string::npos) {
    return "mail_auth_code";
  }
  if (lower.find("dpapi") != std::string::npos ||
      lower.find("encrypted") != std::string::npos ||
      lower.find("protected") != std::string::npos) {
    return "dpapi_credential";
  }
  if (lower.find("cookie") != std::string::npos ||
      lower.find("session") != std::string::npos ||
      lower.find("csrf") != std::string::npos) {
    return "cookie_session";
  }
  if (lower.find("aiquota") != std::string::npos ||
      lower.find("quota") != std::string::npos ||
      lower.find("bearer") != std::string::npos ||
      lower.find("oauth") != std::string::npos ||
      lower.find("token") != std::string::npos) {
    return "ai_quota_token";
  }
  if (lower.find("thirdparty") != std::string::npos ||
      lower.find("third_party") != std::string::npos ||
      lower.find("rawconfig") != std::string::npos ||
      lower.find("raw_config") != std::string::npos ||
      lower.find("loginstate") != std::string::npos ||
      lower.find("login_state") != std::string::npos ||
      lower.find("accountstate") != std::string::npos ||
      lower.find("credentialsjson") != std::string::npos ||
      lower.find("authjson") != std::string::npos) {
    return "third_party_config";
  }
  if (lower.find("logpath") != std::string::npos ||
      lower.find("logfile") != std::string::npos ||
      lower.find("logsdir") != std::string::npos ||
      lower.find("cache") != std::string::npos ||
      lower.find("tempdir") != std::string::npos ||
      lower.find("tmppath") != std::string::npos) {
    return "log_cache_path";
  }
  if (lower.find("calendar") != std::string::npos) {
    return "calendar_credential";
  }
  return "api_key";
}

std::string categoryLabelZh(std::string_view cat) {
  if (cat == "mail_auth_code")
    return "邮箱授权码 / IMAP 密码";
  if (cat == "dpapi_credential")
    return "本机 DPAPI 加密凭据";
  if (cat == "cookie_session")
    return "登录 Cookie / 会话态";
  if (cat == "ai_quota_token")
    return "AI 配额 Token / 鉴权令牌";
  if (cat == "third_party_config")
    return "第三方登录态 / 配置原文";
  if (cat == "log_cache_path")
    return "本机日志与临时缓存路径";
  if (cat == "calendar_credential")
    return "日历私有订阅凭据";
  return "第三方 API Key / 密钥";
}

bool isSafeDataSubpath(const fs::path &dataDir, std::string_view rel,
                       fs::path &outPath) {
  if (dataDir.empty() || !isSafeRelativeSubpath(rel)) {
    return false;
  }
  if (isSymlinkOrReparse(dataDir)) {
    return false;
  }
  const std::string normRel = normalizeForwardSlashes(rel);
  const fs::path base = dataDir.lexically_normal();
  const fs::path candidate = (base / fs::path(normRel)).lexically_normal();
  const auto baseStr = normalizeForwardSlashes(base.string());
  const auto candStr = normalizeForwardSlashes(candidate.string());
  if (candStr.size() <= baseStr.size() ||
      candStr.compare(0, baseStr.size(), baseStr) != 0 ||
      (baseStr.back() != '/' && candStr[baseStr.size()] != '/')) {
    return false;
  }

  // Walk every component under dataDir and reject any symlink, junction/reparse
  // point, or hardlinked regular file.
  std::error_code ec;
  fs::path cur = base;
  fs::path deepestExisting = base;
  std::size_t pos = 0;
  while (pos < normRel.size()) {
    const std::size_t next = normRel.find('/', pos);
    const std::string seg = (next == std::string::npos)
                                ? normRel.substr(pos)
                                : normRel.substr(pos, next - pos);
    const bool isLast = (next == std::string::npos);
    cur /= seg;
    if (isSymlinkOrReparse(cur)) {
      return false;
    }
    const auto st = fs::symlink_status(cur, ec);
    if (!ec && fs::exists(st)) {
      if (!isLast) {
        if (!fs::is_directory(st)) {
          return false;
        }
      } else {
        if (fs::is_regular_file(st) && isHardlinkedFile(cur)) {
          return false;
        }
      }
      deepestExisting = cur;
    }
    if (isLast) {
      break;
    }
    pos = next + 1;
  }

  // Final-path containment check on the deepest existing path inside dataDir.
  if (fs::exists(base, ec) && !ec) {
    const auto baseResolved = getFinalResolvedPath(base);
    const auto deepResolved = getFinalResolvedPath(deepestExisting);
    if (!baseResolved.has_value() || !deepResolved.has_value() ||
        !isResolvedPathContained(*baseResolved, *deepResolved)) {
      return false;
    }
  }

  outPath = candidate;
  return true;
}

bool isDigitsOnly(std::string_view s) {
  if (s.empty() || s.size() > 10) {
    return false;
  }
  for (char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

bool isValidStagingName(std::string_view name) {
  if (!name.starts_with("stage-") || !name.ends_with(".bin")) {
    return false;
  }
  return isDigitsOnly(name.substr(6, name.size() - 10));
}

bool isValidBackupName(std::string_view name) {
  if (!name.starts_with("bak-") || !name.ends_with(".bak")) {
    return false;
  }
  return isDigitsOnly(name.substr(4, name.size() - 8));
}

bool isAllowedMigrationTarget(std::string_view rel) {
  const std::string norm = normalizeForwardSlashes(rel);
  if (norm == "settings.json" || norm == "preferences.json" ||
      norm == "clipboard_history.json") {
    return true;
  }
  static constexpr std::string_view kImgPrefix = "clipboard_images/";
  if (norm.starts_with(kImgPrefix)) {
    const std::string_view fileName =
        std::string_view(norm).substr(kImgPrefix.size());
    if (!isSafeRelativeSubpath(fileName) ||
        fileName.find('/') != std::string_view::npos ||
        fileName.find('\\') != std::string_view::npos) {
      return false;
    }
    return isAllowedImageExtension(fs::path(std::string(fileName)));
  }
  return false;
}

struct MailboxMetadataEntry {
  std::string address;
  std::string server;
};

void inspectMailboxDpapi(const fs::path &dataDir, bool &existsOut,
                         std::vector<MailboxMetadataEntry> &accountsOut) {
  existsOut = false;
  accountsOut.clear();
  if (dataDir.empty()) {
    return;
  }
  fs::path dpapiPath;
  if (!isSafeDataSubpath(dataDir, "mail-account.dpapi", dpapiPath)) {
    return;
  }
  std::string raw;
  if (!readRawFileLimited(dpapiPath, 256u * 1024u, raw) || raw.empty()) {
    return;
  }
  existsOut = true;
#ifdef _WIN32
  struct LocalDataBlob {
    DWORD cbData;
    BYTE *pbData;
  };
  using CryptUnprotectFn = BOOL(WINAPI *)(LocalDataBlob *, LPWSTR *,
                                          LocalDataBlob *, PVOID, PVOID, DWORD,
                                          LocalDataBlob *);
  HMODULE mod = LoadLibraryW(L"crypt32.dll");
  if (!mod) {
    return;
  }
  auto fn = reinterpret_cast<CryptUnprotectFn>(
      GetProcAddress(mod, "CryptUnprotectData"));
  if (fn) {
    LocalDataBlob inBlob{static_cast<DWORD>(raw.size()),
                         reinterpret_cast<BYTE *>(raw.data())};
    LocalDataBlob outBlob{0, nullptr};
    constexpr DWORD kNoUI = 0x1;
    if (fn(&inBlob, nullptr, nullptr, nullptr, nullptr, kNoUI, &outBlob) &&
        outBlob.pbData && outBlob.cbData > 0) {
      std::string plain(reinterpret_cast<const char *>(outBlob.pbData),
                        outBlob.cbData);
      SecureZeroMemory(outBlob.pbData, outBlob.cbData);
      LocalFree(outBlob.pbData);
      JsonValue parsed;
      if (parseJsonStrict(plain, parsed, nullptr) && parsed.isObject()) {
        const auto &root = parsed.asObject();
        auto extractAcc = [&](const JsonValue::Object &accObj) {
          std::string addr;
          std::string srv;
          if (auto it = accObj.find("Address");
              it != accObj.end() && it->second.isString()) {
            addr = it->second.asString();
          } else if (auto it2 = accObj.find("address");
                     it2 != accObj.end() && it2->second.isString()) {
            addr = it2->second.asString();
          }
          if (auto it = accObj.find("Server");
              it != accObj.end() && it->second.isString()) {
            srv = it->second.asString();
          } else if (auto it2 = accObj.find("server");
                     it2 != accObj.end() && it2->second.isString()) {
            srv = it2->second.asString();
          }
          if (!addr.empty() && !isSensitiveValueString(addr)) {
            accountsOut.push_back({std::move(addr), std::move(srv)});
          }
        };
        if (auto it = root.find("accounts");
            it != root.end() && it->second.isArray()) {
          for (const auto &el : it->second.asArray()) {
            if (el.isObject()) {
              extractAcc(el.asObject());
            }
          }
        } else {
          extractAcc(root);
        }
      }
      if (!plain.empty()) {
        SecureZeroMemory(plain.data(), plain.size());
      }
    }
  }
  FreeLibrary(mod);
#endif
}

bool containsSensitiveTextInJson(const JsonValue &val) {
  if (val.isString()) {
    return isSensitiveValueString(val.asString());
  }
  if (val.isArray()) {
    for (const auto &el : val.asArray()) {
      if (containsSensitiveTextInJson(el)) {
        return true;
      }
    }
  } else if (val.isObject()) {
    for (const auto &[k, v] : val.asObject()) {
      if (isSensitiveKeyName(k) || containsSensitiveTextInJson(v)) {
        return true;
      }
    }
  }
  return false;
}

std::optional<JsonValue>
collectClipboardPayload(const fs::path &dataDir, const ExportOptions &options,
                        std::size_t &entryCount, std::size_t &imageCount,
                        std::size_t &skippedImageCount,
                        std::size_t &strippedCount,
                        std::vector<std::string> &strippedKeys) {
  entryCount = 0;
  imageCount = 0;
  skippedImageCount = 0;
  if (!options.includeClipboard || dataDir.empty()) {
    return std::nullopt;
  }

  JsonValue::Array exportedEntries;
  std::set<std::string> referencedImageNames;

  fs::path clipPath;
  std::error_code ec;
  if (isSafeDataSubpath(dataDir, "clipboard_history.json", clipPath) &&
      fs::exists(clipPath, ec) && !ec) {
    std::string rawClip;
    BackupError ignoreErr;
    if (readFileBytes(clipPath, rawClip, ignoreErr)) {
      JsonValue parsedClip;
      if (parseJsonStrict(rawClip, parsedClip, nullptr) &&
          parsedClip.isArray()) {
        for (std::size_t i = 0; i < parsedClip.asArray().size(); ++i) {
          JsonValue item = parsedClip.asArray()[i];
          if (!item.isObject()) {
            continue;
          }
          auto &obj = item.asObject();
          // 若剪贴板条目中任意文本/字段含敏感密钥/令牌/授权头/密文，直接整条跳过避免泄漏
          if (containsSensitiveTextInJson(item)) {
            strippedKeys.push_back("clipboard.entries[" + std::to_string(i) +
                                   "].text");
            ++strippedCount;
            continue;
          }
          // 校验条目引用的图片路径，拒绝路径穿越
          if (const auto imgIt = obj.find("imagePath");
              imgIt != obj.end() && imgIt->second.isString()) {
            const std::string rawImg =
                normalizeForwardSlashes(imgIt->second.asString());
            if (!isSafeRelativeSubpath(rawImg)) {
              ++skippedImageCount;
              obj.erase(imgIt);
            } else {
              std::string fileName = fs::path(rawImg).filename().string();
              if (!isSafeRelativeSubpath(fileName)) {
                ++skippedImageCount;
                obj.erase(imgIt);
              } else {
                imgIt->second = JsonValue("clipboard_images/" + fileName);
                referencedImageNames.insert(fileName);
              }
            }
          }
          strippedCount += stripSensitiveFields(
              item, &strippedKeys,
              "clipboard.entries[" + std::to_string(i) + "]");
          exportedEntries.push_back(std::move(item));
        }
      }
    }
  }
  entryCount = exportedEntries.size();

  JsonValue::Array exportedImages;
  if (options.includeClipboardImages) {
    fs::path imgDir;
    if (isSafeDataSubpath(dataDir, "clipboard_images", imgDir) &&
        fs::exists(imgDir, ec) && !ec && fs::is_directory(imgDir, ec) && !ec &&
        !isSymlinkOrReparse(imgDir)) {
      std::vector<fs::path> candidates;
      for (const auto &entry : fs::directory_iterator(imgDir, ec)) {
        if (ec)
          break;
        candidates.push_back(entry.path());
      }
      std::sort(candidates.begin(), candidates.end());
      std::size_t totalBytes = 0;
      for (const auto &p : candidates) {
        if (exportedImages.size() >= kMaxClipboardImagesCount) {
          ++skippedImageCount;
          continue;
        }
        const std::string name = p.filename().string();
        fs::path verifiedImgPath;
        if (!isSafeRelativeSubpath(name) || !isAllowedImageExtension(p) ||
            !isSafeDataSubpath(dataDir, "clipboard_images/" + name,
                               verifiedImgPath)) {
          ++skippedImageCount;
          continue;
        }
        std::string rawImgBytes;
        if (!readRawFileLimited(verifiedImgPath, options.maxSingleImageBytes,
                                rawImgBytes)) {
          ++skippedImageCount;
          continue;
        }
        const std::string mime = detectImageMimeFromMagic(rawImgBytes);
        if (mime.empty()) {
          // 损坏或伪造扩展名的图片文件安全跳过
          ++skippedImageCount;
          continue;
        }
        if (totalBytes + rawImgBytes.size() > options.maxTotalImageBytes) {
          ++skippedImageCount;
          continue;
        }
        totalBytes += rawImgBytes.size();
        JsonValue::Object imgObj;
        imgObj["name"] = JsonValue(name);
        imgObj["mime"] = JsonValue(mime);
        imgObj["size"] = JsonValue(static_cast<double>(rawImgBytes.size()));
        imgObj["sha256"] = JsonValue(sha256Hex(rawImgBytes));
        imgObj["dataBase64"] = JsonValue(base64Encode(rawImgBytes));
        exportedImages.push_back(JsonValue(std::move(imgObj)));
      }
    }
  }
  imageCount = exportedImages.size();

  JsonValue::Object clipObj;
  clipObj["entries"] = JsonValue(std::move(exportedEntries));
  clipObj["images"] = JsonValue(std::move(exportedImages));
  return JsonValue(std::move(clipObj));
}

bool validateClipboardPayload(const JsonValue &clipVal, BackupError &outError) {
  if (!clipVal.isObject()) {
    outError = {"INVALID_CLIPBOARD", "备份文件 clipboard 字段必须是 JSON 对象",
                "Backup clipboard must be a JSON object"};
    return false;
  }
  const auto &obj = clipVal.asObject();
  if (const auto entIt = obj.find("entries"); entIt != obj.end()) {
    if (!entIt->second.isArray()) {
      outError = {"INVALID_CLIPBOARD", "剪贴板历史 entries 必须是数组",
                  "Clipboard entries must be an array"};
      return false;
    }
    if (entIt->second.asArray().size() > 512) {
      outError = {"INVALID_CLIPBOARD", "剪贴板历史条目超过上限（512）",
                  "Clipboard entries exceed limit (512)"};
      return false;
    }
    for (const auto &entry : entIt->second.asArray()) {
      if (!entry.isObject()) {
        outError = {"INVALID_CLIPBOARD", "剪贴板历史条目必须是对象",
                    "Clipboard entry must be an object"};
        return false;
      }
      if (const auto imgPathIt = entry.asObject().find("imagePath");
          imgPathIt != entry.asObject().end() && imgPathIt->second.isString()) {
        const auto norm =
            normalizeForwardSlashes(imgPathIt->second.asString());
        if (!isSafeRelativeSubpath(norm) ||
            !norm.starts_with("clipboard_images/")) {
          outError = {"UNSAFE_IMAGE_PATH",
                      "剪贴板条目包含非法图片路径（拦截路径穿越）",
                      "Clipboard entry contains unsafe image path"};
          return false;
        }
      }
    }
  }
  if (const auto imgIt = obj.find("images"); imgIt != obj.end()) {
    if (!imgIt->second.isArray()) {
      outError = {"INVALID_CLIPBOARD", "剪贴板图片 images 必须是数组",
                  "Clipboard images must be an array"};
      return false;
    }
    const auto &imgs = imgIt->second.asArray();
    if (imgs.size() > kMaxClipboardImagesCount) {
      outError = {"CLIPBOARD_IMAGES_TOO_MANY", "剪贴板图片数量超过上限",
                  "Clipboard image count exceeds limit"};
      return false;
    }
    std::size_t totalDecoded = 0;
    std::set<std::string> seenNames;
    for (const auto &img : imgs) {
      if (!img.isObject()) {
        outError = {"INVALID_CLIPBOARD_IMAGE", "剪贴板图片条目必须是对象",
                    "Clipboard image entry must be an object"};
        return false;
      }
      const auto &im = img.asObject();
      const auto nameIt = im.find("name");
      const auto b64It = im.find("dataBase64");
      if (nameIt == im.end() || !nameIt->second.isString() ||
          b64It == im.end() || !b64It->second.isString()) {
        outError = {"INVALID_CLIPBOARD_IMAGE",
                    "剪贴板图片缺少 name 或 dataBase64 字段",
                    "Clipboard image missing name or dataBase64"};
        return false;
      }
      const std::string &name = nameIt->second.asString();
      if (!isSafeRelativeSubpath(name) ||
          name.find('/') != std::string::npos ||
          name.find('\\') != std::string::npos ||
          !isAllowedImageExtension(fs::path(name))) {
        outError = {"UNSAFE_IMAGE_PATH",
                    "剪贴板图片文件名非法或存在路径穿越攻击",
                    "Unsafe clipboard image filename or path traversal"};
        return false;
      }
      if (!seenNames.insert(name).second) {
        outError = {"INVALID_CLIPBOARD_IMAGE", "剪贴板图片存在重复文件名",
                    "Duplicate clipboard image filename"};
        return false;
      }
      std::string decoded;
      if (!base64DecodeStrict(b64It->second.asString(), decoded)) {
        outError = {"CORRUPTED_CLIPBOARD_IMAGE",
                    "剪贴板图片 Base64 编码已损坏",
                    "Clipboard image Base64 payload is corrupted"};
        return false;
      }
      if (decoded.empty() || decoded.size() > kMaxSingleClipboardImageBytes) {
        outError = {"CLIPBOARD_IMAGE_TOO_LARGE",
                    "剪贴板单张图片体积超出安全上限",
                    "Clipboard image exceeds size limit"};
        return false;
      }
      totalDecoded += decoded.size();
      if (totalDecoded > kMaxTotalClipboardImagesBytes) {
        outError = {"CLIPBOARD_IMAGE_TOO_LARGE",
                    "剪贴板图片总体积超出安全上限",
                    "Total clipboard images exceed size limit"};
        return false;
      }
      if (detectImageMimeFromMagic(decoded).empty()) {
        outError = {"CORRUPTED_CLIPBOARD_IMAGE",
                    "剪贴板图片文件头损坏或非合法图片格式",
                    "Clipboard image header is corrupted or unsupported"};
        return false;
      }
      if (const auto shaIt = im.find("sha256");
          shaIt != im.end() && shaIt->second.isString() &&
          !shaIt->second.asString().empty()) {
        if (toLowerAscii(shaIt->second.asString()) != sha256Hex(decoded)) {
          outError = {"CORRUPTED_CLIPBOARD_IMAGE",
                      "剪贴板图片 SHA-256 校验和不匹配",
                      "Clipboard image SHA-256 mismatch"};
          return false;
        }
      }
    }
  }
  return true;
}

void cleanupTransactionArtifacts(const fs::path &dataDir) {
  std::error_code ec;
  fs::remove(dataDir / std::string(kMigrationJournalFileName), ec);
  fs::remove_all(dataDir / std::string(kMigrationStagingDirName), ec);
  fs::remove_all(dataDir / std::string(kMigrationBackupDirName), ec);
}

} // namespace

std::string_view stripUtf8Bom(std::string_view input) {
  if (input.size() >= 3 && static_cast<unsigned char>(input[0]) == 0xEFu &&
      static_cast<unsigned char>(input[1]) == 0xBBu &&
      static_cast<unsigned char>(input[2]) == 0xBFu) {
    return input.substr(3);
  }
  return input;
}

bool parseJsonStrict(std::string_view input, JsonValue &out,
                     std::string *errorOut) {
  const auto stripped = stripUtf8Bom(input);
  JsonParser parser(stripped);
  std::string err;
  if (!parser.parse(out, err)) {
    if (errorOut)
      *errorOut = std::move(err);
    return false;
  }
  return true;
}

std::string serializeCanonicalJson(const JsonValue &value) {
  std::string out;
  out.reserve(512);
  serializeJsonImpl(value, out, false, 0);
  return out;
}

std::string serializePrettyJson(const JsonValue &value) {
  std::string out;
  out.reserve(1024);
  serializeJsonImpl(value, out, true, 0);
  out.push_back('\n');
  return out;
}

std::string sha256Hex(std::string_view data) {
  Sha256 hasher;
  hasher.update(reinterpret_cast<const uint8_t *>(data.data()), data.size());
  const auto digest = hasher.finalize();
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (uint8_t b : digest) {
    out.push_back(kHex[(b >> 4) & 0x0Fu]);
    out.push_back(kHex[b & 0x0Fu]);
  }
  return out;
}

std::string base64Encode(std::string_view raw) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((raw.size() + 2u) / 3u) * 4u);
  std::size_t i = 0;
  while (i + 3u <= raw.size()) {
    const uint32_t v =
        (static_cast<uint32_t>(static_cast<unsigned char>(raw[i])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(raw[i + 1])) << 8) |
        static_cast<uint32_t>(static_cast<unsigned char>(raw[i + 2]));
    out.push_back(kTable[(v >> 18) & 0x3Fu]);
    out.push_back(kTable[(v >> 12) & 0x3Fu]);
    out.push_back(kTable[(v >> 6) & 0x3Fu]);
    out.push_back(kTable[v & 0x3Fu]);
    i += 3u;
  }
  const std::size_t rem = raw.size() - i;
  if (rem == 1u) {
    const uint32_t v =
        static_cast<uint32_t>(static_cast<unsigned char>(raw[i])) << 16;
    out.push_back(kTable[(v >> 18) & 0x3Fu]);
    out.push_back(kTable[(v >> 12) & 0x3Fu]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2u) {
    const uint32_t v =
        (static_cast<uint32_t>(static_cast<unsigned char>(raw[i])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(raw[i + 1])) << 8);
    out.push_back(kTable[(v >> 18) & 0x3Fu]);
    out.push_back(kTable[(v >> 12) & 0x3Fu]);
    out.push_back(kTable[(v >> 6) & 0x3Fu]);
    out.push_back('=');
  }
  return out;
}

bool base64DecodeStrict(std::string_view encoded, std::string &out) {
  out.clear();
  if (encoded.empty() || (encoded.size() % 4u) != 0u) {
    return false;
  }
  auto decodeChar = [](char c) -> int {
    if (c >= 'A' && c <= 'Z')
      return c - 'A';
    if (c >= 'a' && c <= 'z')
      return c - 'a' + 26;
    if (c >= '0' && c <= '9')
      return c - '0' + 52;
    if (c == '+')
      return 62;
    if (c == '/')
      return 63;
    return -1;
  };
  out.reserve((encoded.size() / 4u) * 3u);
  for (std::size_t i = 0; i < encoded.size(); i += 4u) {
    const char c0 = encoded[i];
    const char c1 = encoded[i + 1u];
    const char c2 = encoded[i + 2u];
    const char c3 = encoded[i + 3u];
    const int v0 = decodeChar(c0);
    const int v1 = decodeChar(c1);
    if (v0 < 0 || v1 < 0) {
      out.clear();
      return false;
    }
    const bool pad2 = (c2 == '=');
    const bool pad3 = (c3 == '=');
    if (pad2 && !pad3) {
      out.clear();
      return false;
    }
    if ((pad2 || pad3) && (i + 4u != encoded.size())) {
      out.clear();
      return false;
    }
    const int v2 = pad2 ? 0 : decodeChar(c2);
    const int v3 = pad3 ? 0 : decodeChar(c3);
    if ((!pad2 && v2 < 0) || (!pad3 && v3 < 0)) {
      out.clear();
      return false;
    }
    // RFC 4648 §3.5: unused trailing bits before '=' padding MUST be zero.
    if (pad2 && (v1 & 0x0F) != 0) {
      out.clear();
      return false;
    }
    if (!pad2 && pad3 && (v2 & 0x03) != 0) {
      out.clear();
      return false;
    }
    out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
    if (!pad2) {
      out.push_back(static_cast<char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
    }
    if (!pad3) {
      out.push_back(static_cast<char>(((v2 & 0x03) << 6) | v3));
    }
  }
  return true;
}

std::string currentUtcIso8601() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#ifdef _WIN32
  gmtime_s(&utc, &tt);
#else
  gmtime_r(&tt, &utc);
#endif
  char buf[80]{};
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
                utc.tm_min, utc.tm_sec);
  return std::string(buf);
}

std::string defaultBackupFilename() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm localTm{};
#ifdef _WIN32
  localtime_s(&localTm, &tt);
#else
  localtime_r(&tt, &localTm);
#endif
  char buf[64]{};
  std::snprintf(buf, sizeof(buf), "dotisle-backup-%04d%02d%02d.json",
                localTm.tm_year + 1900, localTm.tm_mon + 1, localTm.tm_mday);
  return std::string(buf);
}

bool isSensitiveKeyName(std::string_view key) {
  std::string norm = toLowerAscii(key);
  for (char &c : norm) {
    if (c == '-' || c == '.') {
      c = '_';
    }
  }
  static constexpr std::string_view kPatterns[] = {
      "token",              "apikey",          "api_key",
      "secret",             "password",        "passwd",
      "cookie",             "credential",      "authorization",
      "bearer",             "dpapi",           "encrypted",
      "protected",          "privatekey",      "private_key",
      "sessionkey",         "session_key",     "accesskey",
      "access_key",         "csrf",            "authkey",
      "auth_key",           "authcode",        "auth_code",
      "authheader",         "auth_header",     "oauth",
      "passphrase",         "clientsecret",    "client_secret",
      "imappass",           "smtppass",        "mailpass",
      "rawconfig",          "raw_config",      "thirdpartyconfig",
      "third_party_config", "loginstate",      "login_state",
      "accountstate",       "account_state",   "sessionstate",
      "session_state",      "authjson",        "auth_json",
      "credentialsjson",    "credentials_json", "logpath",
      "log_path",           "logfile",         "log_file",
      "logsdir",            "logs_dir",        "cachepath",
      "cache_path",         "cachedir",        "cache_dir",
      "tempdir",            "temp_dir",        "tmppath",
      "tmp_path"};
  for (const auto pat : kPatterns) {
    if (norm.find(pat) != std::string::npos) {
      return true;
    }
  }
  static constexpr std::string_view kSuffixes[] = {"_key", "_pwd", "_auth",
                                                   "_sid"};
  for (const auto suf : kSuffixes) {
    if (norm.size() > suf.size() &&
        std::string_view(norm).ends_with(suf)) {
      return true;
    }
  }
  return norm == "auth" || norm == "key" || norm == "keys" || norm == "pwd" ||
         norm == "sid";
}

bool isSensitiveValueString(std::string_view value) {
  if (value.size() < 6)
    return false;
  const auto lower = toLowerAscii(value);
  auto isIdentChar = [](char c) -> bool {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
  };
  auto isTokenChar = [](char c) -> bool {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
           c == '+' || c == '/' || c == '=';
  };
  auto hasTokenPrefix = [&](std::string_view src, std::string_view prefix,
                            std::size_t minTail) -> bool {
    std::size_t pos = 0;
    while ((pos = src.find(prefix, pos)) != std::string_view::npos) {
      const bool boundaryOk = (pos == 0) || !isIdentChar(src[pos - 1]);
      if (boundaryOk) {
        std::size_t tail = 0;
        for (std::size_t j = pos + prefix.size();
             j < src.size() && isTokenChar(src[j]); ++j) {
          ++tail;
        }
        if (tail >= minTail) {
          return true;
        }
      }
      pos += prefix.size();
    }
    return false;
  };

  // 1. DPAPI / PEM / private key markers
  if (lower.find("dpapi:") != std::string::npos ||
      value.find("AQAAANCMnd8BFdERjHoAwE/Cl+s") != std::string_view::npos ||
      value.find("-----BEGIN ") != std::string_view::npos) {
    return true;
  }

  // 2. Local log / cache / temp paths
  if (isLocalLogOrCachePath(value)) {
    return true;
  }

  // 3. HTTP Auth / Cookie / API-Key headers anywhere in text
  static constexpr std::string_view kHeaders[] = {
      "authorization:", "proxy-authorization:", "cookie:",
      "set-cookie:",    "x-api-key:",           "x-auth-token:",
      "x-access-token:"};
  for (const auto hdr : kHeaders) {
    std::size_t pos = 0;
    while ((pos = lower.find(hdr, pos)) != std::string::npos) {
      const bool boundaryOk = (pos == 0) || !isIdentChar(lower[pos - 1]);
      if (boundaryOk) {
        std::size_t j = pos + hdr.size();
        while (j < lower.size() && (lower[j] == ' ' || lower[j] == '\t')) {
          ++j;
        }
        if (j + 3 <= lower.size()) {
          return true;
        }
      }
      pos += hdr.size();
    }
  }
  auto isDlpSpace = [](char c) -> bool {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  auto isQuoteChar = [](char c) -> bool {
    return c == '"' || c == '\'' || c == '`';
  };
  for (const std::string_view scheme : {"bearer ", "basic "}) {
    std::size_t pos = 0;
    while ((pos = lower.find(scheme, pos)) != std::string::npos) {
      const bool boundaryOk = (pos == 0) || !isIdentChar(lower[pos - 1]);
      if (boundaryOk) {
        std::size_t j = pos + scheme.size();
        while (j < lower.size() && (lower[j] == ' ' || lower[j] == '\t')) {
          ++j;
        }
        std::size_t tokLen = 0;
        while (j + tokLen < value.size() && !isDlpSpace(value[j + tokLen])) {
          ++tokLen;
        }
        if (tokLen >= 4) {
          return true;
        }
      }
      pos += scheme.size();
    }
  }

  // 4. Known API / OAuth / Cloud / JWT token formats (prefix or embedded)
  if (hasTokenPrefix(value, "sk-", 6) || hasTokenPrefix(value, "ghp_", 6) ||
      hasTokenPrefix(value, "gho_", 6) || hasTokenPrefix(value, "ghu_", 6) ||
      hasTokenPrefix(value, "ghs_", 6) || hasTokenPrefix(value, "ghr_", 6) ||
      hasTokenPrefix(value, "github_pat_", 6) ||
      hasTokenPrefix(value, "xoxb-", 6) || hasTokenPrefix(value, "xoxp-", 6) ||
      hasTokenPrefix(value, "xoxa-", 6) || hasTokenPrefix(value, "xoxr-", 6) ||
      hasTokenPrefix(value, "AIza", 10) || hasTokenPrefix(value, "AKIA", 12) ||
      hasTokenPrefix(value, "ASIA", 12)) {
    return true;
  }
  // JWT three-segment token (anywhere at token boundary)
  {
    std::size_t pos = 0;
    while ((pos = value.find("eyJ", pos)) != std::string_view::npos) {
      if (pos == 0 || !isIdentChar(value[pos - 1])) {
        const auto d1 = value.find('.', pos + 3);
        if (d1 != std::string_view::npos && d1 > pos + 4) {
          const auto d2 = value.find('.', d1 + 1);
          if (d2 != std::string_view::npos && d2 > d1 + 4 &&
              d2 + 2 < value.size()) {
            return true;
          }
        }
      }
      pos += 3;
    }
  }

  // 5. Key=Value / Key:Value / ENV_VAR=Value / camelCase credential assignments anywhere in string
  // Scans original-case value to preserve camelCase / PascalCase word boundaries.
  // Supports '=', ':', ':=', optional quotes around key/value, and '-', '_', '.' separators.
  auto isAssignIdentChar = [](char c) -> bool {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
  };
  auto splitIdentWords = [](std::string_view ident) -> std::vector<std::string> {
    std::vector<std::string> words;
    std::string cur;
    for (std::size_t i = 0; i < ident.size(); ++i) {
      char c = ident[i];
      if (c == '_' || c == '-' || c == '.') {
        if (!cur.empty()) {
          words.push_back(std::move(cur));
          cur.clear();
        }
        continue;
      }
      if (!cur.empty()) {
        const char prev = ident[i - 1];
        const bool isCurUpper = (c >= 'A' && c <= 'Z');
        const bool isPrevLower = (prev >= 'a' && prev <= 'z');
        const bool isPrevDigit = (prev >= '0' && prev <= '9');
        const bool isPrevUpper = (prev >= 'A' && prev <= 'Z');
        const bool isNextLower = (i + 1 < ident.size() &&
                                  ident[i + 1] >= 'a' && ident[i + 1] <= 'z');
        if (isCurUpper &&
            (isPrevLower || isPrevDigit || (isPrevUpper && isNextLower))) {
          words.push_back(std::move(cur));
          cur.clear();
        }
      }
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
      cur.push_back(c);
    }
    if (!cur.empty()) {
      words.push_back(std::move(cur));
    }
    return words;
  };
  auto stripTrailingDigits = [](std::string_view w) -> std::string_view {
    std::size_t end = w.size();
    while (end > 0 && w[end - 1] >= '0' && w[end - 1] <= '9') {
      --end;
    }
    return end == 0 ? w : w.substr(0, end);
  };
  auto inList = [](std::string_view needle,
                   std::initializer_list<std::string_view> list) -> bool {
    for (const auto item : list) {
      if (needle == item)
        return true;
    }
    return false;
  };
  auto isAllDigits = [](std::string_view s) -> bool {
    if (s.empty())
      return false;
    for (char c : s) {
      if (c < '0' || c > '9')
        return false;
    }
    return true;
  };
  auto isPrereleaseStageWord = [&](std::string_view w) -> bool {
    return inList(w, {"alpha", "beta", "gamma", "rc", "final", "preview", "pre",
                      "dev", "canary", "nightly", "snapshot", "ga", "lts",
                      "stable"});
  };
  auto isVersionWord = [&](std::string_view w) -> bool {
    static constexpr std::string_view kPrefixes[] = {
        "version", "revision", "snapshot", "release", "preview", "nightly",
        "hotfix",  "canary",   "stable",   "build",   "patch",   "alpha",
        "gamma",   "final",    "beta",     "ver",     "rev",     "rel",
        "bld",     "dev",      "pre",      "lts",     "rc",      "ga",
        "v",       "r"};
    std::string_view s = w;
    for (int step = 0; step < 3 && !s.empty(); ++step) {
      if (step > 0 && isPrereleaseStageWord(s)) {
        return true;
      }
      bool matched = false;
      for (const auto pfx : kPrefixes) {
        if (s.size() > pfx.size() && s.starts_with(pfx) && s[pfx.size()] >= '0' &&
            s[pfx.size()] <= '9') {
          std::size_t j = pfx.size();
          while (j < s.size() && s[j] >= '0' && s[j] <= '9') {
            ++j;
          }
          s.remove_prefix(j);
          matched = true;
          break;
        }
      }
      if (!matched) {
        return false;
      }
    }
    return s.empty();
  };
  auto isBareVersionLabel = [&](std::string_view w) -> bool {
    return inList(w, {"v", "ver", "version", "rev", "revision", "r", "rel",
                      "release", "build", "bld", "patch", "hotfix", "rc",
                      "alpha", "beta", "gamma", "dev", "preview", "canary",
                      "nightly", "final", "ga", "lts", "stable", "snapshot",
                      "pre"});
  };
  auto stripOneVersionSuffix = [&](auto &&self,
                                   const std::vector<std::string> &words,
                                   std::size_t n) -> std::size_t {
    if (n < 2)
      return n;
    if (isVersionWord(words[n - 1])) {
      return n - 1;
    }
    if (isPrereleaseStageWord(words[n - 1]) && n >= 3) {
      if (const std::size_t prev = self(self, words, n - 1); prev < n - 1) {
        return prev;
      }
    }
    if (isAllDigits(words[n - 1])) {
      std::size_t k = n - 1;
      while (k > 0 && isAllDigits(words[k - 1])) {
        --k;
      }
      if (k >= 2 &&
          (isVersionWord(words[k - 1]) || isBareVersionLabel(words[k - 1]))) {
        return k - 1;
      }
    }
    return n;
  };
  auto isValueSuffixWord = [&](std::string_view raw,
                               std::string_view base) -> bool {
    return raw == "b64" || raw == "base64" ||
           inList(base,
                  {"value",        "values",      "val",        "vals",
                   "str",          "strs",        "string",     "strings",
                   "text",         "texts",       "data",       "raw",
                   "plain",        "plaintext",   "clear",      "cleartext",
                   "body",         "bodies",      "payload",    "payloads",
                   "content",      "contents",    "blob",       "blobs",
                   "bytes",        "hash",        "hashes",     "hashed",
                   "digest",       "digests",     "encoded",    "decoded",
                   "decrypted",    "masked",      "unmasked",   "serialized",
                   "deserialized", "salted",      "unsalted",   "hex",
                   "header",       "headers",     "param",      "params",
                   "encrypted",    "ciphertext",  "ciphertexts","cipher",
                   "ciphers",      "protected",   "unprotected","sealed",
                   "unsealed",     "wrapped",     "unwrapped",  "hmac",
                   "hmacs",        "signature",   "signatures", "signed",
                   "sig",          "sigs",        "dumped",     "exported"});
  };
  auto isFlagAmbiguousValueSuffix = [&](std::string_view base) -> bool {
    return inList(base,
                  {"protected",    "unprotected", "encrypted",    "sealed",
                   "unsealed",     "wrapped",     "unwrapped",    "encoded",
                   "decoded",      "hashed",      "signed",       "salted",
                   "unsalted",     "masked",      "unmasked",     "decrypted",
                   "serialized",   "deserialized","dumped",       "exported",
                   "ciphertext",   "ciphertexts", "cipher",       "ciphers",
                   "hmac",         "hmacs",       "signature",    "signatures",
                   "sig",          "sigs",        "hash",         "hashes",
                   "digest",       "digests"});
  };
  auto isChainedValueSuffixes = [&](std::string_view rest) -> bool {
    if (rest.empty())
      return false;
    static constexpr std::string_view kSuffixes[] = {
        "deserialized", "ciphertexts", "unprotected", "serialized",
        "signatures",   "plaintext",   "ciphertext",  "cleartext",
        "encrypted",    "protected",   "decrypted",   "signature",
        "unwrapped",    "unmasked",    "unsealed",    "unsalted",
        "exported",     "payloads",    "contents",    "encoded",
        "decoded",      "payload",     "content",     "wrapped",
        "strings",      "digests",     "headers",     "ciphers",
        "string",       "digest",      "base64",      "cipher",
        "header",       "sealed",      "salted",      "hashed",
        "signed",       "masked",      "dumped",      "bodies",
        "values",       "hashes",      "params",      "value",
        "plain",        "clear",       "bytes",       "param",
        "texts",        "blobs",       "hmacs",       "text",
        "data",         "body",        "blob",        "hash",
        "hmac",         "vals",        "strs",        "sigs",
        "val",          "str",         "raw",         "b64",
        "hex",          "sig"};
    static constexpr std::string_view kVerPrefixes[] = {
        "version", "revision", "snapshot", "release", "preview", "nightly",
        "hotfix",  "canary",   "stable",   "build",   "patch",   "alpha",
        "gamma",   "final",    "beta",     "ver",     "rev",     "rel",
        "bld",     "dev",      "pre",      "lts",     "rc",      "ga",
        "v",       "r"};
    static constexpr std::string_view kStageWords[] = {
        "snapshot", "preview", "nightly", "canary", "stable", "alpha",
        "gamma",    "final",   "beta",    "dev",    "pre",    "lts",
        "rc",       "ga"};
    bool matchedSuffix = false;
    std::string_view s = rest;
    while (!s.empty()) {
      bool matched = false;
      for (const auto suf : kSuffixes) {
        if (s.starts_with(suf)) {
          s.remove_prefix(suf.size());
          matchedSuffix = true;
          matched = true;
          break;
        }
      }
      if (matched)
        continue;
      for (const auto vp : kVerPrefixes) {
        if (s.size() > vp.size() && s.starts_with(vp) && s[vp.size()] >= '0' &&
            s[vp.size()] <= '9') {
          std::size_t j = vp.size();
          while (j < s.size() && s[j] >= '0' && s[j] <= '9') {
            ++j;
          }
          s.remove_prefix(j);
          for (const auto st : kStageWords) {
            if (s.starts_with(st)) {
              s.remove_prefix(st.size());
              break;
            }
          }
          matched = true;
          break;
        }
      }
      if (matched)
        continue;
      if (isAllDigits(s)) {
        return matchedSuffix;
      }
      return false;
    }
    return matchedSuffix;
  };
  auto isUnseparatedSensitiveCompound = [&](std::string_view raw) -> bool {
    static constexpr std::string_view kRoots[] = {
        "authorizationcode", "verificationcode", "confirmationcode",
        "activationcode",    "invitationcode",   "enrollmentcode",
        "encryptionkey",     "twofactorcode",    "challengecode",
        "recoverycode",      "securitycode",     "refreshtoken",
        "clientsecret",      "sessiontoken",     "authorization",
        "accesstoken",       "bearertoken",      "onetimecode",
        "pairingcode",       "passphrase",       "signingkey",
        "privatekey",        "credential",       "oauthtoken",
        "backupcode",        "invitecode",       "unlockcode",
        "verifycode",        "accesscode",       "signincode",
        "redeemcode",        "authtoken",        "resetcode",
        "logincode",         "accesskey",        "secretkey",
        "masterkey",         "password",         "passcode",
        "authcode",          "2facode",          "pincode",
        "session",           "idtoken",          "passwd",
        "secret",            "apikey",           "cookie",
        "bearer",            "token",            "oauth",
        "auth",              "pass",             "csrf",
        "jwt",               "pwd"};
    for (const auto root : kRoots) {
      if (raw.size() > root.size() && raw.starts_with(root)) {
        if (isChainedValueSuffixes(raw.substr(root.size()))) {
          return true;
        }
      }
    }
    return false;
  };
  auto isStrictBooleanLiteral = [&](std::string_view raw) -> bool {
    if (raw.size() < 2 || raw.size() > 5)
      return false;
    std::string folded;
    folded.reserve(raw.size());
    for (char c : raw) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
      folded.push_back(c);
    }
    return inList(folded, {"true", "false", "yes", "no", "on", "off"});
  };
  auto isLowEntropyStatusLiteral = [&](std::string_view raw) -> bool {
    if (raw.size() < 2 || raw.size() > 16)
      return false;
    std::string folded;
    folded.reserve(raw.size());
    for (char c : raw) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
      folded.push_back(c);
    }
    return inList(folded,
                  {"enabled",       "disabled",     "active",
                   "inactive",      "true",         "false",
                   "yes",           "no",           "on",
                   "off",           "none",         "auto",
                   "null",          "required",     "optional",
                   "prompt",        "default",      "inherit",
                   "always",        "never",        "enable",
                   "disable",       "manual",       "unset",
                   "unknown",       "nil",          "undefined",
                   "empty",         "anonymous",    "guest",
                   "allow",         "allowed",      "deny",
                   "denied",        "forbidden",    "permitted",
                   "prohibited",    "rejected",     "accepted",
                   "approved",      "unapproved",   "blocked",
                   "unblocked",     "granted",      "revoked",
                   "trusted",       "untrusted",    "authorized",
                   "unauthorized",  "restricted",   "unrestricted",
                   "exempt",        "bypassed",     "skip",
                   "skipped",       "ignore",       "ignored",      "force",
                   "ask",           "strict",       "lax",
                   "pending",       "expired",      "idle",
                   "ready",         "open",         "closed",
                   "ok",            "valid",        "invalid",
                   "automatic",     "custom",       "standard",
                   "simple",        "normal",       "basic",
                   "implicit",      "explicit",     "passive",
                   "silent",        "interactive",  "public",
                   "local",         "remote",       "static",
                   "dynamic",       "managed",      "unmanaged",
                   "legacy",        "system",       "builtin",
                   "external",      "internal",     "shared",
                   "isolated",      "readonly",     "readwrite",
                   "persistent",    "ephemeral",    "temporary",
                   "permanent",     "unlimited",    "infinite",
                   "limited",       "bounded",      "unbounded",
                   "supported",     "unsupported",  "available",
                   "unavailable",   "connected",    "disconnected",
                   "authenticated", "unauthenticated", "verified",
                   "unverified",    "healthy",      "unhealthy",
                   "running",       "stopped",      "paused",
                   "started",       "completed",    "complete",
                   "finished",      "cancelled",    "canceled",
                   "aborted",       "terminated",   "suspended",
                   "locked",        "unlocked",     "busy",
                   "queued",        "waiting",      "loading",
                   "initializing",  "initialized",  "uninitialized",
                   "configured",    "unconfigured", "synced",
                   "unsynced",      "cached",       "fresh",
                   "stale",         "current",      "processing",
                   "succeeded",     "passed",       "failed",
                   "success",       "timeout",      "timedout",
                   "offline",       "online",       "detached",
                   "attached",      "bound",        "unbound",
                   "degraded",      "maintenance",  "deprecated",
                   "obsolete",      "archived",     "deleted",
                   "removed",       "cleared",      "reset",
                   "missing",       "absent",       "present",
                   "found",
                   "error",         "warning",      "info",
                   "debug",         "verbose",      "quiet",
                   // Progressive / lifecycle -ing forms
                   "starting",      "stopping",     "restarting",
                   "pausing",       "resuming",     "authenticating",
                   "authorizing",   "verifying",    "validating",
                   "upgrading",     "downgrading",  "connecting",
                   "disconnecting", "reconnecting", "syncing",
                   "refreshing",    "renewing",     "revoking",
                   "expiring",      "closing",      "opening",
                   "creating",      "deleting",     "updating",
                   "checking",      "migrating",    "retrying",
                   "throttling",    "draining",     "terminating",
                   "suspending",    "locking",      "unlocking",
                   "enabling",      "disabling",    "signing",
                   "encrypting",    "decrypting",   "rotating",
                   "provisioning",  "deprovisioning","bootstrapping",
                   "handshaking",   "negotiating",  "reloading",
                   "unloading",     "booting",      "rebooting",
                   "polling",       "probing",      "fetching",
                   "sending",       "receiving",    "uploading",
                   "downloading",   "streaming",    "buffering",
                   "caching",       "routing",      "proxying",
                   "forwarding",    "redirecting",  "committing",
                   "aborting",      "cancelling",   "canceling",
                   "completing",    "finishing",    "failing",
                   "recovering",    "restoring",    "healing",
                   "warming",       "scaling",      "balancing",
                   "registering",   "unregistering","deregistering",
                   "subscribing",   "unsubscribing","binding",
                   "unbinding",     "attaching",    "detaching",
                   "activating",    "deactivating", "enrolling",
                   "issuing",       "exchanging",   "challenging",
                   "auditing",      "logging",      "tracing",
                   "monitoring",    "idling",       "sleeping",
                   "waking",        "blocking",     "unblocking",
                   "granting",      "denying",      "allowing",
                   "rejecting",     "accepting",    "approving",
                   "forbidding",    "permitting",   "restricting",
                   "bypassing",     "skipping",     "ignoring",
                   "forcing",       "asking",       "prompting",
                   "configuring",   "reconfiguring","cleaning",
                   "purging",       "flushing",     "shutting",
                   "rolling",
                   // Standard auth protocols and schemes
                   "negotiate",     "ntlm",         "ntlmv1",
                   "ntlmv2",        "digest",       "kerberos",
                   "kerberos5",     "krb5",         "spnego",
                   "gssapi",        "oauth",        "oauth1",
                   "oauth2",        "oidc",         "openid",
                   "saml",          "saml1",        "saml2",
                   "ldap",          "ldaps",        "mtls",
                   "tls",           "ssl",          "pki",
                   "x509",          "jwt",          "jws",
                   "jwe",           "bearer",       "apikey",
                   "hmac",          "scram",        "cram",
                   "plain",         "login",        "sso",
                   "mfa",           "2fa",          "otp",
                   "totp",          "hotp",         "fido",
                   "fido2",         "webauthn",     "passkey",
                   "u2f",           "radius",       "tacacs",
                   "pam",           "aws4",         "sigv4",
                   "pkce",          "form",         "cookie",
                   "session",       "token",        "certificate",
                   "cert",          "mutual",       "delegated",
                   "federated",     "integrated",   "windows",
                   "ad",            "adfs",         "azuread",
                   "entra",         "okta",         "auth0",
                   "cognito",       "keycloak",     "cas",
                   "wsfed",         "pap",          "chap",
                   "eap",           "peap",         "mschap",
                   "mschapv2",      "ssh",          "pgp",
                   "gpg",           "hawk",         "dpop",
                   "gnap",          "spiffe",       "spire",
                   // Bounded compound status enums
                   "read-only",     "read_only",    "read-write",
                   "read_write",    "in-progress",  "in_progress",
                   "timed-out",     "timed_out",    "not-found",
                   "not_found",     "not-ready",    "not_ready",
                   "not-set",       "not_set",      "opt-in",
                   "opt_in",        "opt-out",      "opt_out",
                   "mutual-tls",    "mutual_tls",   "client-cert",
                   "client_cert",   "fail-open",    "fail_open",
                   "fail-closed",   "fail_closed",  "pre-auth",
                   "pre_auth",      "no-auth",      "no_auth",
                   "non-interactive","non_interactive"});
  };
  auto isLowEntropyNumericLiteral = [](std::string_view raw) -> bool {
    if (raw.empty())
      return false;
    std::size_t i = 0;
    if (raw[i] == '+' || raw[i] == '-') {
      ++i;
    }
    if (i >= raw.size())
      return false;
    // Standard radix integers (strictly bounded to prevent hex/binary key leaks; no '%' allowed)
    if (i + 2 <= raw.size() && raw[i] == '0' &&
        (raw[i + 1] == 'x' || raw[i + 1] == 'X' || raw[i + 1] == 'b' ||
         raw[i + 1] == 'B' || raw[i + 1] == 'o' || raw[i + 1] == 'O')) {
      const char baseChar = raw[i + 1];
      i += 2;
      if (i >= raw.size())
        return false;
      auto isRadixDigit = [baseChar](char c) -> bool {
        if (baseChar == 'b' || baseChar == 'B') {
          return c == '0' || c == '1';
        }
        if (baseChar == 'o' || baseChar == 'O') {
          return c >= '0' && c <= '7';
        }
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
               (c >= 'A' && c <= 'F');
      };
      const std::size_t maxDigits =
          (baseChar == 'b' || baseChar == 'B')
              ? 16
              : ((baseChar == 'o' || baseChar == 'O') ? 11 : 8);
      std::size_t digits = 0;
      bool prevDigit = false;
      while (i < raw.size()) {
        const char c = raw[i];
        if (isRadixDigit(c)) {
          ++digits;
          if (digits > maxDigits)
            return false;
          prevDigit = true;
          ++i;
        } else if (c == '_' && prevDigit && i + 1 < raw.size() &&
                   isRadixDigit(raw[i + 1])) {
          prevDigit = false;
          ++i;
        } else {
          return false;
        }
      }
      return digits >= 1 && digits <= maxDigits;
    }
    if (raw.size() > 20)
      return false;
    std::size_t end = raw.size();
    if (end > i && raw[end - 1] == '%') {
      --end;
    }
    if (i >= end)
      return false;
    std::size_t intDigits = 0;
    bool usedComma = false;
    bool usedUnderscore = false;
    bool prevDigit = false;
    while (i < end) {
      const char c = raw[i];
      if (c >= '0' && c <= '9') {
        ++intDigits;
        prevDigit = true;
        ++i;
      } else if (c == '_' && !usedComma && prevDigit && i + 1 < end &&
                 raw[i + 1] >= '0' && raw[i + 1] <= '9') {
        usedUnderscore = true;
        prevDigit = false;
        ++i;
      } else if (c == ',' && !usedUnderscore && !usedComma && intDigits >= 1 &&
                 intDigits <= 3) {
        usedComma = true;
        while (i < end && raw[i] == ',') {
          ++i;
          if (i + 3 > end || raw[i] < '0' || raw[i] > '9' ||
              raw[i + 1] < '0' || raw[i + 1] > '9' || raw[i + 2] < '0' ||
              raw[i + 2] > '9') {
            return false;
          }
          i += 3;
          intDigits += 3;
          if (i < end && ((raw[i] >= '0' && raw[i] <= '9') || raw[i] == '_')) {
            return false;
          }
        }
        break;
      } else {
        break;
      }
    }
    std::size_t fracDigits = 0;
    if (i < end && raw[i] == '.') {
      ++i;
      prevDigit = false;
      while (i < end) {
        const char c = raw[i];
        if (c >= '0' && c <= '9') {
          ++fracDigits;
          prevDigit = true;
          ++i;
        } else if (c == '_' && !usedComma && prevDigit && i + 1 < end &&
                   raw[i + 1] >= '0' && raw[i + 1] <= '9') {
          prevDigit = false;
          ++i;
        } else {
          break;
        }
      }
    }
    if (intDigits + fracDigits == 0)
      return false;
    if (i < end && (raw[i] == 'e' || raw[i] == 'E')) {
      ++i;
      if (i < end && (raw[i] == '+' || raw[i] == '-')) {
        ++i;
      }
      std::size_t expDigits = 0;
      prevDigit = false;
      while (i < end) {
        const char c = raw[i];
        if (c >= '0' && c <= '9') {
          ++expDigits;
          prevDigit = true;
          ++i;
        } else if (c == '_' && !usedComma && prevDigit && i + 1 < end &&
                   raw[i + 1] >= '0' && raw[i + 1] <= '9') {
          prevDigit = false;
          ++i;
        } else {
          break;
        }
      }
      if (expDigits == 0 || expDigits > 4)
        return false;
    }
    return i == end;
  };
  auto isMetricWord = [&](std::string_view w) -> bool {
    return inList(w,
                  {"max", "min", "count", "total", "num", "avg", "limit",
                   "size", "budget", "window", "length", "len", "quota",
                   "timeout", "retries", "retry"});
  };
  auto hasMetricPrefix = [&](const std::vector<std::string_view> &baseWords,
                             std::size_t n) -> bool {
    for (std::size_t i = 0; i + 1 < n; ++i) {
      if (isMetricWord(baseWords[i])) {
        return true;
      }
    }
    return false;
  };
  auto hasPolicyPrefix = [&](const std::vector<std::string_view> &baseWords,
                             std::size_t n) -> bool {
    for (std::size_t i = 0; i + 1 < n; ++i) {
      if (baseWords[i] == "policy") {
        return true;
      }
    }
    return false;
  };
  auto isSecurityCodePrefix = [&](std::string_view w) -> bool {
    return inList(w, {"auth", "pass", "access", "secret", "oauth", "security",
                      "verify", "authorization", "verification", "recovery",
                      "otp", "totp", "mfa", "backup", "reset", "confirmation",
                      "confirm", "invite", "invitation", "activation",
                      "activate", "unlock", "login", "signin", "signup",
                      "redeem", "pin", "pairing", "pair", "enroll",
                      "enrollment", "challenge", "onetime", "2fa",
                      "twofactor"});
  };
  // Returns:
  //   0 = not sensitive
  //   1 = weak/context-sensitive (*Auth / *Session / flag-ambiguous derived; stripped unless value is a low-entropy status/boolean literal)
  //   2 = weak metric-prefixed (*Auth / *Session / *Token / *Cookie with metric/policy prefix, or bare plural "tokens"/"cookies"/"sessions"; stripped unless value is a low-entropy status or numeric literal)
  //   3 = strong sensitive credential key (always stripped, even for boolean literals)
  //   4 = value-carrier-suffixed sensitive key (stripped unless value is a strict boolean literal true/false/yes/no/on/off)
  auto isSensitiveCoreWords = [&](const std::vector<std::string> &rawWords,
                                  const std::vector<std::string_view> &baseWords,
                                  std::size_t n, bool allowValueRoot) -> int {
    if (n == 0)
      return 0;
    const std::string_view last = baseWords[n - 1];
    const std::string_view rawLast = rawWords[n - 1];

    // Exact single-word roots (e.g. bare auth, session, pat; also authValue/sessionValue after suffix strip).
    if (n == 1) {
      if (inList(last, {"auth", "session", "pat"})) {
        return 3;
      }
      if (last == "sessions") {
        return allowValueRoot ? 3 : 2;
      }
    }

    // "pass" root only when carrying a value/hash suffix (e.g. passHash, userPassHash, dbPassValue).
    if (allowValueRoot && last == "pass") {
      return 3;
    }

    // Rule 1: Sensitive terminal word (with metric/count/policy-prefix guard on "token"/"tokens"/"cookie"/"cookies").
    if (inList(last, {"password", "passwords", "passwd", "pwd", "passphrase",
                      "passphrases", "passcode", "passcodes", "secret",
                      "secrets", "credential", "credentials", "apikey",
                      "apikeys", "privatekey", "privatekeys", "authcode",
                      "sessionid", "jsessionid", "csrftoken", "clientsecret",
                      "accesstoken", "refreshtoken", "authtoken",
                      "sessiontoken", "bearertoken", "bearerjwt", "idtoken",
                      "oauthtoken", "authorization", "bearer", "jwt", "oauth",
                      "csrf", "sid", "secretkey", "signingkey", "signingsecret",
                      "masterkey", "encryptionkey", "webhooksecret",
                      "privatetoken"})) {
      return 3;
    }
    if (last == "token" || last == "tokens" || last == "cookie" ||
        last == "cookies") {
      if (!allowValueRoot && n == 1 &&
          (last == "tokens" || last == "cookies")) {
        return 2;
      }
      if (n >= 2 &&
          (hasPolicyPrefix(baseWords, n) || hasMetricPrefix(baseWords, n))) {
        return 2;
      }
      return 3;
    }
    if (last.size() > 5 && last.ends_with("codes") &&
        isSecurityCodePrefix(last.substr(0, last.size() - 5))) {
      return 3;
    }
    if (last.size() > 4 && last.ends_with("code") &&
        isSecurityCodePrefix(last.substr(0, last.size() - 4))) {
      return 3;
    }
    if (isUnseparatedSensitiveCompound(rawLast)) {
      return 3;
    }

    // Rule 2: Sensitive compound "*Key" / "*Keys" (excludes plain "key", "hotkey", "shortcutKey", "primaryKey", etc.).
    if ((last == "key" || last == "keys") && n >= 2) {
      if (inList(baseWords[n - 2],
                 {"api", "access", "private", "secret", "signing", "master",
                  "encryption", "encrypt", "decrypt", "app", "auth", "session",
                  "client", "ssh", "gpg", "pgp", "rsa", "tls", "ssl", "license",
                  "consumer", "service", "webhook", "oauth", "jwt", "bearer",
                  "csrf", "token", "hmac", "aes", "cipher", "recovery",
                  "shared", "sdk", "admin", "pass", "mail", "smtp", "imap",
                  "db", "proxy", "account"})) {
        return 3;
      }
    }

    // Rule 3: Sensitive "*Code"/"*Codes", "*Id", "cf_clearance", and context-sensitive "*Auth"/"*Session"/"*Sessions" compounds.
    if (n >= 2) {
      const std::string_view prev = baseWords[n - 2];
      if (last == "code" || last == "codes") {
        if (isSecurityCodePrefix(prev)) {
          return 3;
        }
        if (n >= 3 && ((baseWords[n - 3] == "one" && prev == "time") ||
                       (baseWords[n - 3] == "two" && prev == "factor"))) {
          return 3;
        }
      } else if (last == "id") {
        if (inList(prev, {"session", "jsession"})) {
          return 3;
        }
      } else if (last == "clearance") {
        if (prev == "cf") {
          return 3;
        }
      } else if (last == "policy") {
        if (inList(prev, {"cookie", "cookies", "token", "tokens"})) {
          return 2;
        }
      } else if (last == "auth" || last == "session" || last == "sessions") {
        if (hasMetricPrefix(baseWords, n)) {
          return 2;
        }
        return allowValueRoot ? 3 : 1;
      }
    }
    return 0;
  };
  auto isSensitiveAssignIdent = [&](std::string_view ident) -> int {
    if (ident.empty())
      return 0;
    const auto words = splitIdentWords(ident);
    if (words.empty())
      return 0;
    std::size_t n = words.size();
    std::vector<std::string_view> baseWords;
    baseWords.reserve(n);
    for (const auto &w : words) {
      baseWords.push_back(stripTrailingDigits(w));
    }

    // Strip trailing version tokens/groups (e.g. accessTokenV2, accessTokenVer2, accessTokenVersion2,
    // accessTokenRev2, accessTokenV2_0, accessTokenRelease2, accessTokenBuild7, accessTokenV2Beta, accessTokenVer2Final).
    for (;;) {
      const std::size_t nextN =
          stripOneVersionSuffix(stripOneVersionSuffix, words, n);
      if (nextN == n) {
        break;
      }
      n = nextN;
    }

    if (const int level = isSensitiveCoreWords(words, baseWords, n, false);
        level > 0) {
      return level;
    }

    // Iteratively strip chained value-carrying suffixes and interleaved version tokens,
    // then reuse core sensitive-root rules (preserving metric/count/policy guards).
    std::size_t m = n;
    bool strippedValueSuffix = false;
    std::string_view outermostSuffix;
    while (m >= 2) {
      if (const std::size_t nextM =
              stripOneVersionSuffix(stripOneVersionSuffix, words, m);
          nextM < m) {
        m = nextM;
        continue;
      }
      if (isValueSuffixWord(words[m - 1], baseWords[m - 1])) {
        if (!strippedValueSuffix) {
          outermostSuffix = baseWords[m - 1];
        }
        --m;
        strippedValueSuffix = true;
        continue;
      }
      break;
    }
    if (strippedValueSuffix) {
      if (const int coreLevel =
              isSensitiveCoreWords(words, baseWords, m, true);
          coreLevel > 0) {
        if (coreLevel == 2) {
          return 2;
        }
        if (isFlagAmbiguousValueSuffix(outermostSuffix)) {
          return 1;
        }
        return 4;
      }
    }
    return 0;
  };
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] != '=' && value[i] != ':') {
      continue;
    }
    if (value[i] == ':' && i + 2 < value.size() && value[i + 1] == '/' &&
        value[i + 2] == '/') {
      continue;
    }
    std::size_t assignEnd = i + 1;
    if (value[i] == ':' && i + 1 < value.size() && value[i + 1] == '=') {
      assignEnd = i + 2;
    }
    std::size_t endIdent = i;
    if (value[i] == '=') {
      if (endIdent >= 3 && value[endIdent - 1] == '>' &&
          value[endIdent - 2] == '>' && value[endIdent - 3] == '>') {
        endIdent -= 3;
      } else if (endIdent >= 2 &&
                 ((value[endIdent - 1] == '|' && value[endIdent - 2] == '|') ||
                  (value[endIdent - 1] == '?' && value[endIdent - 2] == '?') ||
                  (value[endIdent - 1] == '&' && value[endIdent - 2] == '&') ||
                  (value[endIdent - 1] == '<' && value[endIdent - 2] == '<') ||
                  (value[endIdent - 1] == '>' && value[endIdent - 2] == '>') ||
                  (value[endIdent - 1] == '*' && value[endIdent - 2] == '*'))) {
        endIdent -= 2;
      } else if (endIdent >= 1) {
        switch (value[endIdent - 1]) {
        case '+':
        case '-':
        case '*':
        case '/':
        case '%':
        case '&':
        case '|':
        case '^':
          --endIdent;
          break;
        default:
          break;
        }
      }
    }
    while (endIdent > 0 && (value[endIdent - 1] == ' ' ||
                            value[endIdent - 1] == '\t')) {
      --endIdent;
    }
    if (endIdent > 0 && isQuoteChar(value[endIdent - 1])) {
      --endIdent;
      while (endIdent > 0 && value[endIdent - 1] == '\\') {
        --endIdent;
      }
    }
    std::size_t startIdent = endIdent;
    while (startIdent > 0 && isAssignIdentChar(value[startIdent - 1])) {
      --startIdent;
    }
    const std::string_view ident(value.data() + startIdent,
                                 endIdent - startIdent);
    if (const int sensLevel = isSensitiveAssignIdent(ident); sensLevel > 0) {
      std::size_t vPos = assignEnd;
      while (vPos < value.size() &&
             (value[vPos] == ' ' || value[vPos] == '\t')) {
        ++vPos;
      }
      if (vPos >= value.size()) {
        continue;
      }
      std::size_t bsCount = 0;
      while (vPos + bsCount < value.size() && value[vPos + bsCount] == '\\') {
        ++bsCount;
      }
      std::size_t vLen = 0;
      std::size_t valStart = vPos;
      std::size_t valEnd = vPos;
      if (vPos + bsCount < value.size() &&
          isQuoteChar(value[vPos + bsCount])) {
        const char quote = value[vPos + bsCount];
        std::size_t p = vPos + bsCount + 1;
        valStart = p;
        while (p < value.size() && value[p] != '\r' && value[p] != '\n') {
          if (value[p] == '\\') {
            std::size_t k = 0;
            while (p + k < value.size() && value[p + k] == '\\') {
              ++k;
            }
            if (p + k < value.size() && value[p + k] == quote) {
              if (bsCount == 0) {
                if (k % 2 == 1) {
                  p += k + 1;
                  vLen += k / 2 + 1;
                  continue;
                }
                vLen += k / 2;
                break;
              }
              if (k <= bsCount) {
                break;
              }
              p += k + 1;
              ++vLen;
              continue;
            }
            if (bsCount == 0 && p + 1 < value.size()) {
              p += 2;
              ++vLen;
            } else {
              p += k;
              vLen += k;
            }
            continue;
          }
          if (value[p] == quote) {
            break;
          }
          ++p;
          ++vLen;
        }
        valEnd = p;
      } else {
        while (vPos + vLen < value.size()) {
          const char c = value[vPos + vLen];
          if (isDlpSpace(c) || isQuoteChar(c) || c == '&' || c == ';' ||
              c == ',' || c == '}' || c == ']' || c == ')') {
            break;
          }
          ++vLen;
        }
        valEnd = vPos + vLen;
      }
      if (vLen >= 3) {
        const std::string_view rawVal(value.data() + valStart,
                                      valEnd - valStart);
        if (sensLevel == 3) {
          return true;
        }
        if (sensLevel == 4) {
          if (!isStrictBooleanLiteral(rawVal)) {
            return true;
          }
        } else if (sensLevel == 2) {
          if (!isLowEntropyStatusLiteral(rawVal) &&
              !isLowEntropyNumericLiteral(rawVal)) {
            return true;
          }
        } else if (!isLowEntropyStatusLiteral(rawVal)) {
          return true;
        }
      }
    }
  }

  // 6. URL embedded credentials (://user:pass@) or private/auth query params
  if (const auto schemePos = lower.find("://");
      schemePos != std::string_view::npos) {
    const auto authStart = schemePos + 3;
    const auto slashPos = lower.find('/', authStart);
    const auto atPos = lower.find('@', authStart);
    if (atPos != std::string_view::npos &&
        (slashPos == std::string_view::npos || atPos < slashPos)) {
      if (lower.find(':', authStart) < atPos) {
        return true;
      }
    }
    static constexpr std::string_view kUrlMarkers[] = {
        "/private-",     "?token=",        "&token=",        "#token=",
        "?access_token=","&access_token=", "#access_token=", "?refresh_token=",
        "&refresh_token=","?id_token=",    "&id_token=",     "?auth_token=",
        "&auth_token=",  "?key=",          "&key=",          "?apikey=",
        "&apikey=",      "?api_key=",      "&api_key=",      "?secret=",
        "&secret=",      "?password=",     "&password=",     "?passwd=",
        "&passwd=",      "?auth=",         "&auth=",         "?auth_code=",
        "&auth_code=",   "?sig=",          "&sig=",          "?signature=",
        "&signature=",   "?session=",      "&session=",      "?sid=",
        "&sid=",         "?cookie=",       "&cookie="};
    for (const auto m : kUrlMarkers) {
      if (lower.find(m) != std::string::npos) {
        return true;
      }
    }
  }
  return false;
}

std::size_t stripSensitiveFields(JsonValue &value,
                                 std::vector<std::string> *strippedKeys,
                                 std::string_view prefix) {
  std::size_t count = 0;
  if (value.isObject()) {
    auto &obj = value.asObject();
    for (auto it = obj.begin(); it != obj.end();) {
      const std::string fullPath =
          prefix.empty() ? it->first : (std::string(prefix) + "." + it->first);
      const bool keySensitive = isSensitiveKeyName(it->first);
      const bool valSensitive =
          it->second.isString() && isSensitiveValueString(it->second.asString());
      if (keySensitive || valSensitive) {
        if (strippedKeys)
          strippedKeys->push_back(fullPath);
        it = obj.erase(it);
        ++count;
      } else {
        if (it->second.isArray() && isStructuredAllowlistArray(it->first)) {
          auto &arr = it->second.asArray();
          for (std::size_t i = 0; i < arr.size(); ++i) {
            if (!arr[i].isObject()) {
              continue;
            }
            auto &elemObj = arr[i].asObject();
            const std::string elemPrefix =
                fullPath + "[" + std::to_string(i) + "]";
            for (auto eit = elemObj.begin(); eit != elemObj.end();) {
              const std::string fieldPath = elemPrefix + "." + eit->first;
              const bool notAllowed =
                  !isAllowedKeyForStructuredArray(it->first, eit->first);
              const bool elemKeySens = isSensitiveKeyName(eit->first);
              const bool elemValSens =
                  eit->second.isString() &&
                  isSensitiveValueString(eit->second.asString());
              if (notAllowed || elemKeySens || elemValSens) {
                if (strippedKeys)
                  strippedKeys->push_back(fieldPath);
                eit = elemObj.erase(eit);
                ++count;
              } else {
                count += stripSensitiveFields(eit->second, strippedKeys,
                                              fieldPath);
                ++eit;
              }
            }
          }
        } else {
          count += stripSensitiveFields(it->second, strippedKeys, fullPath);
        }
        ++it;
      }
    }
  } else if (value.isArray()) {
    auto &arr = value.asArray();
    for (std::size_t i = 0; i < arr.size();) {
      const std::string elemPath =
          std::string(prefix) + "[" + std::to_string(i) + "]";
      if (arr[i].isString() && isSensitiveValueString(arr[i].asString())) {
        if (strippedKeys)
          strippedKeys->push_back(elemPath);
        arr.erase(arr.begin() + static_cast<std::ptrdiff_t>(i));
        ++count;
      } else {
        count += stripSensitiveFields(arr[i], strippedKeys, elemPath);
        ++i;
      }
    }
  }
  return count;
}

std::vector<StrippedCategorySummary>
summarizeStrippedCategories(const std::vector<std::string> &strippedKeys) {
  std::map<std::string, std::size_t> counts;
  for (const auto &kp : strippedKeys) {
    counts[classifyStrippedKeyPath(kp)]++;
  }
  std::vector<StrippedCategorySummary> out;
  out.reserve(counts.size());
  for (const auto &[cat, cnt] : counts) {
    out.push_back({cat, categoryLabelZh(cat), cnt});
  }
  return out;
}

std::vector<CredentialHint> buildReenterCredentialHints(
    const JsonValue &settings,
    const std::vector<StrippedCategorySummary> &stripped) {
  std::vector<CredentialHint> hints;
  std::set<std::string> seen;
  auto addHint = [&](std::string id, std::string title, std::string loc,
                     std::string reason) {
    if (seen.insert(id).second) {
      hints.push_back({std::move(id), std::move(title), std::move(loc),
                       std::move(reason)});
    }
  };

  for (const auto &s : stripped) {
    if (s.category == "mail_auth_code") {
      addHint("mail_auth_code", "邮箱授权码 / IMAP 密码",
              "扩展与集成 → 邮箱验证码",
              "备份时已剥离邮箱授权码与密码，请在新电脑重新授权");
    } else if (s.category == "ai_quota_token" || s.category == "cookie_session" ||
               s.category == "dpapi_credential") {
      addHint("ai_quota_credentials", "AI 配额 Cookie / Token / 登录态",
              "扩展与集成 → AI 额度监控",
              "备份时已剥离本机 DPAPI 密文与登录会话，请在新电脑重新登录或粘贴令牌");
    } else if (s.category == "api_key" || s.category == "third_party_config") {
      addHint("third_party_api_key", "第三方中转站 / 服务 API Key",
              "扩展与集成 → AI 额度监控 / 插件配置",
              "备份时已剥离明文 API Key 与第三方原始凭据，请在新电脑重新填写");
    } else if (s.category == "calendar_credential") {
      addHint("calendar_credential", "日历私有订阅鉴权链接",
              "扩展与集成 → 日历同步",
              "备份时已剥离包含私有 Token 或账号密码的日历订阅地址");
    }
  }

  if (settings.isObject()) {
    const auto &obj = settings.asObject();
    if (const auto it = obj.find("MailAccounts");
        it != obj.end() && it->second.isArray() &&
        !it->second.asArray().empty()) {
      addHint("mail_auth_code", "邮箱授权码 / IMAP 密码",
              "扩展与集成 → 邮箱验证码",
              "检测到已配置邮箱账号，请在新电脑重新填写各邮箱的 IMAP 授权码");
    }
    if (const auto it = obj.find("AiQuotaSources");
        it != obj.end() && it->second.isArray() &&
        !it->second.asArray().empty()) {
      addHint("third_party_api_key", "第三方中转站 / 服务 API Key",
              "扩展与集成 → AI 额度监控",
              "检测到已保留 AI 额度来源配置，请在新电脑重新填写对应 API Key 或 Token");
    }
    if (const auto it = obj.find("AiQuotaMonitor");
        it != obj.end() && it->second.isObject()) {
      const auto &qm = it->second.asObject();
      if (const auto en = qm.find("enabled");
          en != qm.end() && en->second.asBool(false)) {
        addHint("ai_quota_credentials", "AI 配额 Cookie / Token / 登录态",
                "扩展与集成 → AI 额度监控",
                "已开启 AI 额度监控，请在新电脑重新登录或更新各平台 Cookie/Token");
      }
    }
    if (const auto it = obj.find("CalendarSources");
        it != obj.end() && it->second.isArray() &&
        !it->second.asArray().empty()) {
      addHint("calendar_credential", "日历私有订阅鉴权链接",
              "扩展与集成 → 日历同步",
              "检测到已配置日历订阅源，如使用私有鉴权链接请在新电脑核对并重填");
    }
  }
  return hints;
}

JsonValue defaultSettingsObject() {
  // Strictly aligned with Cpp/island-core/src/model.cpp defaults() and Go
  // prefs.DefaultIslandSettingsMap().
  static constexpr std::string_view kCoreDefaultsJson = R"({
        "Language":"zh-CN",
        "Animation":true,"HoverExpand":false,"AlwaysOnTop":true,"HideWhenPaused":true,
        "ClickAnywhereExpand":true,"CompactTranslation":true,"ChineseTwoLine":true,
        "AutoCompactWidth":true,"CompactWidth":260,"AutoCompactMaxWidth":420,
        "PlayerResponseMode":"All","IgnoredSources":["Browser"],"LocalFolders":[],
        "SelectedSources":["Netease","QQMusic","Kugou","Kuwo","SodaMusic","Spotify","AppleMusic","YouTubeMusic","PotPlayer","Foobar2000","MusicBee","AIMP","SaltPlayer","LXMusic","MusicFree","Cider","YesPlayMusic"],
        "Display":"","Floating":false,"SwipeActivities":true,"TopFraction":0.015,
        "MultiMonitor":{"enabled":false,"routingMode":"Mirror","perMonitorFullscreenHide":true,"enabledDisplays":[]},
        "PluginCards":{"enabled":true,"directory":"","maxCards":8,"refreshIntervalMs":2000},
        "dockMode":"Top","dragToSideDock":true,
        "sideDock":{"edge":"Left","yRatio":0.45,"expandTrigger":"Click","coverProgressStyle":"Stroke","englishRotate90":true},
        "taskbar":{"autoAvoidIcons":true,"alignMode":"Auto","positionPct":0,"expandTrigger":"Click","showPlayerBadge":true,"coverProgressStyle":"Stroke","noLyricDisplay":{"searching":"Title","instrumental":"Title","notFound":"Title","customText":"","hideSearchingHint":false}},
        "idleFallback":{"mode":"FallbackChain","pauseGraceSeconds":15,"sessionDebounceMs":1800,"aiFailureTolerance":2,"allowWheelSwitch":true},
        "TaskbarModeEnabled":false,"TaskbarAlwaysShow":true,"TaskbarStyle":"Transparent","TaskbarDockAlign":"Auto","TaskbarPosition":0,"TaskbarWidth":340,
        "HiddenDisplay":"Strip","EdgeHoverRevealEnabled":false,"CapsuleCornerRadius":21,"AutoStart":false,
        "MusicClickOpenApp":false,"TranslationButton":true,"TimerMonoDigits":true,"NotificationClickOpenApp":true,
        "IslandResidentShowSystem":false,"IslandResidentShowDevices":false,
        "ReduceMotionEnabled":false,"ExpandedTextColor":"#FFFFFF","ExpandedComponentColor":"#A9E6CD",
        "IslandColorSource":"Content","IslandDynamicSeedColor":"#A9E6CD","IslandFontFamily":"",
        "CoverBackground":false,"ExpandedMonetEnabled":true,"LyricColorFromCover":true,"ExpandedCoverOverlay":false,
        "ClassicCapsuleMaterial":"SmokedCrystal","IslandMaterial":"SmokedCrystal","MiniMaterial":"SmokedCrystal","MiniExpandedMaterial":"SmokedCrystal","PopupMaterial":"SmokedCrystal",
        "AcrylicCardFrost":40,"AcrylicCardOpacity":60,"AcrylicCapsuleFrost":40,"AcrylicCapsuleOpacity":0,
        "MusicGlowEnabled":false,"TimerGlowEnabled":false,"UpdateGlowEnabled":false,"MusicGlowMode":"Breath","MusicLyricGlow":true,
        "MailExtensionEnabled":true,"WidgetSystemEnabled":true,"WeatherAlertsEnabled":true,"WeatherCity":"",
        "StartupSignatureEnabled":true,"StartupGreetingEnabled":true,"HiddenEdgeStripEnabled":true,"DynamicColorHighContrast":false,
        "AcrylicAdjustTarget":"Card","NeteaseCdpPort":"9223","GestureTutorialSeen":false,"GesturePracticeSeen":false,
        "AutoCheckUpdatesEnabled":false,"UpdateChannel":"stable","UpdateSource":"gitcode","WeChatTaskbarWarningAccepted":false,"LocalFoldersConfigured":false,
        "ReminderPlugins":{"hydration":{"enabled":false,"minutes":60,"goalMl":2000,"dailyGoalMl":2000,"servingMl":250},"sedentary":{"enabled":false,"minutes":45}},
        "AiQuotaMonitor":{"enabled":false,"codex":false,"claude":false,"antigravity":false,"cursor":false,"codexQuestions":false,"fiveHour":20,"weekly":10,"relayCurrency":"USD"},
        "AiQuotaSources":[],
        "CalendarSync":{"enabled":false,"refreshMinutes":15,"leadMinutes":15},
        "CalendarSources":[],
        "AiSessionMonitor":{"enabled":false,"claude":true,"codex":true,"gemini":true,"activeWindowSec":600,"allowApproval":true,"jumpToWindow":true},
        "DesktopWidgets":[],
        "ImAggregator":{"enabled":true,"uiaReadBody":true,"wechat":false,"qq":true,"discord":true,"telegram":true,"dingtalk":true,"feishu":true,"wecom":true,"dedupeWindowSeconds":8,"uiaTimeoutMs":350,"uiaThrottleMs":1200,"maxConversations":24},
        "WeChatMessageHintsEnabled":false,"WeComMessageHintsEnabled":true,"FeishuMessageHintsEnabled":true,"DingTalkMessageHintsEnabled":true,
        "AppEntryRemindersEnabled":false,"AppUsageRemindersEnabled":false,
        "IslandSizeMode":"Classic","IslandModuleOrder":null,"VerificationCodeEnabled":true,
        "TransportTheme":"Layered","MusicExpandedLayout":"Console","ProgressBarStyle":"Normal","ProgressBarThumb":"Pill","ProgressBarThumbEnabled":false,"ProgressBarThumbSpin":false,
        "Translation":true,"WordHighlight":true,"LyricProgressColor":"#DDF6FF","FontSize":14,
        "HideIslandWhenFullscreen":true,"IslandKeepVisibleEnabled":false,"IslandResidentShowTime":true,
        "IslandOpacity":100,"CenterX":0.5,"ProgressBarGlow":true,"BrowserMediaEnabled":false,"OnlineSongInfo":true,"OffsetMilliseconds":0,
        "TodoIslandEnabled":true,"TodoRemindersEnabled":true,"TodoDefaultColor":"#F3D79B",
        "QuickReminderHotkey":"",
        "FocusPauseOnLock":false,"FocusCountUp":false,"SettingsTheme":"System","ControlCenterStartPage":"overview",
        "SettingsLightAccentColor":"#2563EB","SettingsDarkAccentColor":"#6EA8FF","ControlCenterMonetEnabled":true,
        "ControlCenterDynamicColorEnabled":false,"ControlCenterColorSource":"Content","ControlCenterCustomColor":"#9ABFE8",
        "NotificationsEnabled":true,"PauseNotifications":false,"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
        "HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
        "MouseConnectionRemindersEnabled":false,"KeyboardConnectionRemindersEnabled":false,
        "NotificationHistoryEnabled":true,"NotificationHistoryDays":7,"NotificationWhitelistEnabled":false,"NotificationBlacklistEnabled":false,
        "NotificationAllowedApps":["QQNT","QQ"],"NotificationBlockedApps":[],
        "FileShelfEnabled":true,"FileShelfMaxItems":24,
        "ClipboardHistoryEnabled":false,"ClipboardMaxItems":50,"ClipboardMaxItemBytes":65536,"ClipboardExcludeSensitive":true,
        "NotificationInboxEnabled":true,"NotificationInboxMaxItems":80,
        "IslandTopGap":3,"IslandDualSatellite":true,"Motion":{"Radius":30,"Duration":480,"CollapseDuration":440,"Spring":{"Stiffness":380,"Damping":28,"Mass":0.8}},
        "SystemStateHintPlacement":"Island","SystemStateHintsEnabled":true,"CapsLockHintEnabled":true,"NumLockHintEnabled":true,"MicrophoneMuteHintEnabled":true,"TouchpadHintEnabled":true,
        "WorkflowModules":[{"id":"builtin-thinking","name":"整理思路","minutes":5,"kind":0},{"id":"builtin-focus","name":"专注","minutes":25,"kind":1},
        {"id":"builtin-rest","name":"休息","minutes":5,"kind":2},{"id":"builtin-review","name":"复盘","minutes":10,"kind":3},
        {"id":"builtin-move","name":"活动一下","minutes":3,"kind":4},{"id":"builtin-custom","name":"自定义","minutes":10,"kind":5}]
    })";
  JsonValue out;
  parseJsonStrict(kCoreDefaultsJson, out, nullptr);
  return out;
}

JsonValue normalizeSettingsObject(const JsonValue &input) {
  JsonValue merged = defaultSettingsObject();
  auto &dst = merged.asObject();
  if (input.isObject()) {
    for (const auto &[k, v] : input.asObject()) {
      auto defIt = dst.find(k);
      if (defIt != dst.end()) {
        // Allow null for nullable fields like IslandModuleOrder.
        if (k == "IslandModuleOrder" && (v.isNull() || v.isArray())) {
          dst[k] = v;
          continue;
        }
        if (defIt->second.data.index() != v.data.index()) {
          // Type mismatch: keep canonical default instead of corrupting config.
          continue;
        }
      }
      dst[k] = v;
    }
  }

  auto clampField = [&](const char *key, double lo, double hi,
                        double fallback) {
    auto it = dst.find(key);
    double v = (it != dst.end() && it->second.isNumber())
                   ? it->second.asNumber()
                   : fallback;
    if (!std::isfinite(v))
      v = fallback;
    dst[key] = JsonValue(std::clamp(v, lo, hi));
  };

  clampField("CompactWidth", 180.0, 420.0, 260.0);
  clampField("AutoCompactMaxWidth", 260.0, 600.0, 420.0);
  clampField("FontSize", 10.0, 28.0, 14.0);
  clampField("IslandOpacity", 20.0, 100.0, 100.0);
  clampField("TopFraction", 0.0, 0.95, 0.015);
  clampField("CenterX", 0.05, 0.95, 0.5);
  clampField("TaskbarPosition", 0.0, 100.0, 0.0);
  clampField("TaskbarWidth", 220.0, 640.0, 340.0);
  clampField("OffsetMilliseconds", -10000.0, 10000.0, 0.0);
  clampField("NotificationHistoryDays", 1.0, 30.0, 7.0);
  clampField("FileShelfMaxItems", 5.0, 100.0, 24.0);
  clampField("ClipboardMaxItems", 5.0, 200.0, 50.0);
  clampField("ClipboardMaxItemBytes", 1024.0, 262144.0, 65536.0);
  clampField("NotificationInboxMaxItems", 10.0, 200.0, 80.0);
  {
    auto it = dst.find("CapsuleCornerRadius");
    double r = (it != dst.end() && it->second.isNumber())
                   ? it->second.asNumber()
                   : 21.0;
    dst["CapsuleCornerRadius"] =
        JsonValue(r <= 0.0 ? 21.0 : std::clamp(r, 8.0, 32.0));
  }

  if (auto it = dst.find("Language");
      it != dst.end() && it->second.isString()) {
    dst["Language"] = JsonValue(normalizeLanguage(it->second.asString()));
  } else {
    dst["Language"] = JsonValue(std::string("zh-CN"));
  }
  if (auto it = dst.find("TaskbarStyle");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "Transparent" &&
       it->second.asString() != "Pill")) {
    dst["TaskbarStyle"] = JsonValue(std::string("Transparent"));
  }
  if (auto it = dst.find("TaskbarDockAlign");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "Free" && it->second.asString() != "Auto" &&
       it->second.asString() != "Left" && it->second.asString() != "Right")) {
    dst["TaskbarDockAlign"] = JsonValue(std::string("Auto"));
  }
  if (auto it = dst.find("HiddenDisplay");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "None" && it->second.asString() != "Strip" &&
       it->second.asString() != "Mini")) {
    dst["HiddenDisplay"] = JsonValue(std::string("Strip"));
  }
  if (auto it = dst.find("SettingsTheme");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "System" && it->second.asString() != "Light" &&
       it->second.asString() != "Dark")) {
    dst["SettingsTheme"] = JsonValue(std::string("System"));
  }

  stripSensitiveFields(merged);
  return merged;
}

std::string computePayloadChecksum(
    const JsonValue &settings, const std::optional<JsonValue> &preferences,
    const std::optional<JsonValue> &clipboard) {
  JsonValue::Object payload;
  payload["settings"] = settings;
  if (preferences.has_value()) {
    payload["preferences"] = *preferences;
  }
  if (clipboard.has_value()) {
    payload["clipboard"] = *clipboard;
  }
  return sha256Hex(serializeCanonicalJson(JsonValue(std::move(payload))));
}

bool atomicWriteFile(const fs::path &path, std::string_view bytes,
                     BackupError &error) {
  if (path.empty()) {
    error = {"INVALID_PATH", "目标文件路径为空",
             "Destination file path is empty"};
    return false;
  }
  if (bytes.size() > kMaxBackupBytes) {
    error = {"FILE_TOO_LARGE", "写入数据超过 16 MB 上限",
             "Payload exceeds 16 MB limit"};
    return false;
  }
  std::error_code ec;
  const auto parent = path.parent_path();
  if (!parent.empty()) {
    if (fs::exists(parent, ec) && !ec && isSymlinkOrReparse(parent)) {
      error = {"SYMLINK_REJECTED", "目标父目录为符号链接或重解析点，拒绝写入",
               "Destination parent directory is a symlink or reparse point"};
      return false;
    }
    fs::create_directories(parent, ec);
    if (ec) {
      error = {"IO_WRITE_FAILED", "无法创建目标目录",
               "Failed to create destination directory"};
      return false;
    }
    if (isSymlinkOrReparse(parent)) {
      error = {"SYMLINK_REJECTED", "目标父目录为符号链接或重解析点，拒绝写入",
               "Destination parent directory is a symlink or reparse point"};
      return false;
    }
  }
  if (isSymlinkOrReparse(path)) {
    error = {"SYMLINK_REJECTED", "目标文件为符号链接或重解析点，拒绝覆盖",
             "Destination file is a symlink or reparse point"};
    return false;
  }
  const auto tempPath = parent / (".dotisle-backup-" + randomHex(8) + ".tmp");

#ifdef _WIN32
  HANDLE h = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr,
                         CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    error = {"IO_WRITE_FAILED", "无法创建临时文件（目录可能为只读）",
             "Failed to create temporary file"};
    return false;
  }
  std::size_t offset = 0;
  bool ok = true;
  while (offset < bytes.size()) {
    const DWORD chunk = static_cast<DWORD>(
        std::min<std::size_t>(bytes.size() - offset, 1u << 20));
    DWORD written = 0;
    if (!WriteFile(h, bytes.data() + offset, chunk, &written, nullptr) ||
        written != chunk) {
      ok = false;
      break;
    }
    offset += written;
  }
  if (ok && !FlushFileBuffers(h)) {
    ok = false;
  }
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(tempPath.c_str());
    error = {"IO_WRITE_FAILED", "写入临时文件失败",
             "Failed to write or flush temporary file"};
    return false;
  }
  if (!MoveFileExW(tempPath.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(tempPath.c_str());
    error = {"IO_WRITE_FAILED", "原子替换目标文件失败，原文件已保留",
             "Atomic file replace failed; original file preserved"};
    return false;
  }
  return true;
#else
  const int fd = ::open(tempPath.c_str(),
                        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
  if (fd < 0) {
    error = {"IO_WRITE_FAILED", "无法创建临时文件（目录可能为只读）",
             "Failed to create temporary file"};
    return false;
  }
  std::size_t offset = 0;
  bool ok = true;
  while (offset < bytes.size()) {
    const ssize_t n = ::write(fd, bytes.data() + offset, bytes.size() - offset);
    if (n <= 0) {
      ok = false;
      break;
    }
    offset += static_cast<std::size_t>(n);
  }
  if (ok && ::fsync(fd) != 0) {
    ok = false;
  }
  if (::close(fd) != 0) {
    ok = false;
  }
  if (!ok) {
    fs::remove(tempPath, ec);
    error = {"IO_WRITE_FAILED", "写入临时文件失败",
             "Failed to write or sync temporary file"};
    return false;
  }
  fs::rename(tempPath, path, ec);
  if (ec) {
    fs::remove(tempPath, ec);
    error = {"IO_WRITE_FAILED", "原子替换目标文件失败，原文件已保留",
             "Atomic file replace failed; original file preserved"};
    return false;
  }
  return true;
#endif
}

RecoveryResult recoverPendingBackupTransaction(const fs::path &dataDir) {
  RecoveryResult result;
  if (dataDir.empty()) {
    return result;
  }
  if (isSymlinkOrReparse(dataDir)) {
    result.hadPendingTransaction = true;
    result.recovered = false;
    result.error = {"SYMLINK_REJECTED", "数据目录为符号链接或重解析点，拒绝执行事务恢复",
                    "Data directory is a symlink or reparse point"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }

  const fs::path journalPath =
      dataDir / std::string(kMigrationJournalFileName);
  const fs::path stagingDir =
      dataDir / std::string(kMigrationStagingDirName);
  const fs::path backupDir = dataDir / std::string(kMigrationBackupDirName);

  std::error_code ec;
  const bool hasJournal =
      fs::exists(fs::symlink_status(journalPath, ec)) && !ec;
  const bool hasStaging =
      fs::exists(fs::symlink_status(stagingDir, ec)) && !ec;
  const bool hasBackup =
      fs::exists(fs::symlink_status(backupDir, ec)) && !ec;
  if (!hasJournal && !hasStaging && !hasBackup) {
    return result;
  }

  result.hadPendingTransaction = true;
  if ((hasJournal && isSymlinkOrReparse(journalPath)) ||
      (hasStaging && isSymlinkOrReparse(stagingDir)) ||
      (hasBackup && isSymlinkOrReparse(backupDir))) {
    result.recovered = false;
    result.error = {"SYMLINK_REJECTED",
                    "迁移事务目录或日志为符号链接/重解析点，已保留现场并中止恢复",
                    "Migration transaction artifact is a symlink or reparse point"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }

  if (!hasJournal) {
    bool hasBackupFiles = false;
    if (hasBackup && fs::is_directory(backupDir, ec) && !ec) {
      for (const auto &entry : fs::directory_iterator(backupDir, ec)) {
        (void)entry;
        hasBackupFiles = true;
        break;
      }
    }
    if (hasBackupFiles) {
      // 缺少 journal 但备份目录存在真实备份文件：绝不删除备份目录，保留现场报错
      result.recovered = false;
      result.error = {"MISSING_JOURNAL",
                      "缺少迁移事务日志但检测到备份文件，已保留备份目录以便人工恢复",
                      "Migration journal is missing while backup files exist; artifacts preserved"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }
    cleanupTransactionArtifacts(dataDir);
    result.recovered = true;
    result.messageZh = "已清理空的迁移事务暂存目录";
    result.messageEn = "Cleaned up empty migration transaction directories";
    return result;
  }

  // 严格读取并校验 journal Schema（版本常量、状态枚举、文件表白名单与映射）
  std::string rawJournal;
  BackupError readErr;
  JsonValue journalJson;
  if (!readFileBytes(journalPath, rawJournal, readErr) ||
      !parseJsonStrict(rawJournal, journalJson, nullptr) ||
      !journalJson.isObject()) {
    result.recovered = false;
    result.error = {"CORRUPTED_JOURNAL",
                    "迁移事务日志已损坏或截断，已保留备份现场以免丢失配置",
                    "Migration journal is corrupted or truncated; backup artifacts preserved"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }

  const auto &jObj = journalJson.asObject();
  const auto verIt = jObj.find("version");
  if (verIt == jObj.end() || !verIt->second.isNumber() ||
      verIt->second.asNumber() != static_cast<double>(kMigrationJournalVersion)) {
    result.recovered = false;
    result.error = {"UNSUPPORTED_JOURNAL_VERSION",
                    "迁移事务日志版本不受支持，已保留备份现场并拒绝执行恢复",
                    "Unsupported migration journal version; backup artifacts preserved"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }

  const auto stateIt = jObj.find("state");
  if (stateIt == jObj.end() || !stateIt->second.isString()) {
    result.recovered = false;
    result.error = {"INVALID_JOURNAL_STATE",
                    "迁移事务日志缺少合法状态字段，已保留备份现场",
                    "Migration journal missing valid state; backup artifacts preserved"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }
  const std::string &state = stateIt->second.asString();
  if (state != "committing" && state != "committed") {
    result.recovered = false;
    result.error = {"INVALID_JOURNAL_STATE",
                    "迁移事务日志包含未识别的状态，已保留备份现场并拒绝执行恢复",
                    "Unrecognized migration journal state; backup artifacts preserved"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }

  const auto filesIt = jObj.find("files");
  if (filesIt == jObj.end() || !filesIt->second.isArray() ||
      filesIt->second.asArray().empty() ||
      filesIt->second.asArray().size() > 128u) {
    result.recovered = false;
    result.error = {"INVALID_JOURNAL_FILES",
                    "迁移事务日志文件列表无效，已保留备份现场",
                    "Migration journal files list is invalid; backup artifacts preserved"};
    result.messageZh = result.error.messageZh;
    result.messageEn = result.error.messageEn;
    return result;
  }

  auto isHexSha256 = [](std::string_view s) -> bool {
    if (s.size() != 64u) {
      return false;
    }
    for (char c : s) {
      const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                      (c >= 'A' && c <= 'F');
      if (!ok) {
        return false;
      }
    }
    return true;
  };

  struct ValidatedEntry {
    std::string rel;
    fs::path targetPath;
    bool existedBefore = false;
    std::string backupName;
    fs::path backupPath;
    std::string backupBytes;
    bool shouldRemovePartial = false;
  };
  std::vector<ValidatedEntry> entries;
  entries.reserve(filesIt->second.asArray().size());
  std::set<std::string> seenRels;

  const auto &filesArr = filesIt->second.asArray();
  for (std::size_t idx = 0; idx < filesArr.size(); ++idx) {
    const auto &entry = filesArr[idx];
    if (!entry.isObject()) {
      result.recovered = false;
      result.error = {"INVALID_JOURNAL_ENTRY",
                      "迁移事务日志条目格式非法，已保留备份现场",
                      "Invalid migration journal entry; backup artifacts preserved"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }
    const auto &fObj = entry.asObject();
    const auto relIt = fObj.find("relativePath");
    const auto exIt = fObj.find("existedBefore");
    const auto stgIt = fObj.find("stagingName");
    const auto bakIt = fObj.find("backupName");
    const auto stgHashIt = fObj.find("stagingSha256");
    const auto bakHashIt = fObj.find("backupSha256");
    if (relIt == fObj.end() || !relIt->second.isString() ||
        exIt == fObj.end() || !exIt->second.isBool() ||
        stgIt == fObj.end() || !stgIt->second.isString() ||
        bakIt == fObj.end() || !bakIt->second.isString() ||
        stgHashIt == fObj.end() || !stgHashIt->second.isString()) {
      result.recovered = false;
      result.error = {"INVALID_JOURNAL_ENTRY",
                      "迁移事务日志条目缺少必填字段（含内容哈希校验），已保留备份现场",
                      "Migration journal entry missing required fields"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }
    const std::string rel = normalizeForwardSlashes(relIt->second.asString());
    if (!isAllowedMigrationTarget(rel)) {
      result.recovered = false;
      result.error = {"UNSAFE_JOURNAL_PATH",
                      "迁移事务日志包含不允许的目标路径，已拒绝恢复并保留现场",
                      "Migration journal contains disallowed target path"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }
    if (!seenRels.insert(rel).second) {
      result.recovered = false;
      result.error = {"INVALID_JOURNAL_ENTRY",
                      "迁移事务日志包含重复目标路径，已保留现场",
                      "Migration journal contains duplicate relativePath"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }
    const std::string expectedStageName =
        "stage-" + std::to_string(idx) + ".bin";
    const std::string &stgName = stgIt->second.asString();
    if (!isValidStagingName(stgName) || stgName != expectedStageName) {
      result.recovered = false;
      result.error = {"INVALID_JOURNAL_ENTRY",
                      "迁移事务日志暂存文件名与条目编号不匹配，已保留现场",
                      "Migration journal stagingName does not match entry index"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }
    const std::string expectedStgHash =
        toLowerAscii(stgHashIt->second.asString());
    if (!isHexSha256(expectedStgHash)) {
      result.recovered = false;
      result.error = {"INVALID_JOURNAL_ENTRY",
                      "迁移事务日志暂存文件哈希格式非法，已保留现场",
                      "Migration journal stagingSha256 is invalid"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }

    const bool existedBefore = exIt->second.asBool();
    const std::string &bakName = bakIt->second.asString();
    const std::string expectedBakName = "bak-" + std::to_string(idx) + ".bak";
    std::string expectedBakHash;
    if (existedBefore) {
      if (!isValidBackupName(bakName) || bakName != expectedBakName) {
        result.recovered = false;
        result.error = {"INVALID_JOURNAL_ENTRY",
                        "迁移事务日志备份文件名与条目编号不匹配，已保留现场",
                        "Migration journal backupName does not match entry index"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }
      if (bakHashIt == fObj.end() || !bakHashIt->second.isString() ||
          !isHexSha256(bakHashIt->second.asString())) {
        result.recovered = false;
        result.error = {"INVALID_JOURNAL_ENTRY",
                        "迁移事务日志缺少合法备份文件哈希，已保留现场",
                        "Migration journal backupSha256 is missing or invalid"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }
      expectedBakHash = toLowerAscii(bakHashIt->second.asString());
    } else {
      if (!bakName.empty() ||
          (bakHashIt != fObj.end() && bakHashIt->second.isString() &&
           !bakHashIt->second.asString().empty())) {
        result.recovered = false;
        result.error = {"INVALID_JOURNAL_ENTRY",
                        "迁移事务日志备份字段与存在标志冲突，已保留现场",
                        "Migration journal backup fields inconsistent with existedBefore"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }
    }

    fs::path targetPath;
    if (!isSafeDataSubpath(dataDir, rel, targetPath)) {
      result.recovered = false;
      result.error = {"UNSAFE_JOURNAL_PATH",
                      "迁移目标路径存在符号链接或越界风险，已拒绝恢复并保留现场",
                      "Migration target path is unsafe or points through a reparse point"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }

    fs::path stagePath;
    const std::string relStage =
        std::string(kMigrationStagingDirName) + "/" + stgName;
    if (!isSafeDataSubpath(dataDir, relStage, stagePath)) {
      result.recovered = false;
      result.error = {"UNSAFE_JOURNAL_PATH",
                      "迁移暂存路径存在符号链接或越界风险，已保留现场",
                      "Migration staging file path is unsafe"};
      result.messageZh = result.error.messageZh;
      result.messageEn = result.error.messageEn;
      return result;
    }

    std::string bakBytes;
    fs::path bakPath;
    bool shouldRemovePartial = false;

    if (state == "committing") {
      // 1. 强校验对应 stage-<idx>.bin 确实存在且内容哈希与 journal 一致
      std::string stageBytes;
      BackupError stgReadErr;
      if (!readFileBytes(stagePath, stageBytes, stgReadErr,
                         /*allowEmpty=*/true)) {
        result.recovered = false;
        result.error = {"INVALID_JOURNAL_STAGING",
                        "迁移暂存文件 " + stgName +
                            " 缺失或无法读取，拒绝执行恢复并保留现场",
                        "Migration staging file missing or unreadable"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }
      if (sha256Hex(stageBytes) != expectedStgHash) {
        result.recovered = false;
        result.error = {"STAGING_HASH_MISMATCH",
                        "迁移暂存文件 " + stgName +
                            " 内容哈希与日志不符，拒绝执行恢复并保留现场",
                        "Migration staging file SHA-256 mismatch"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }

      if (existedBefore) {
        const std::string relBak =
            std::string(kMigrationBackupDirName) + "/" + bakName;
        if (!isSafeDataSubpath(dataDir, relBak, bakPath)) {
          result.recovered = false;
          result.error = {"UNSAFE_JOURNAL_PATH",
                          "迁移备份路径存在符号链接或越界风险，已保留现场",
                          "Migration backup file path is unsafe"};
          result.messageZh = result.error.messageZh;
          result.messageEn = result.error.messageEn;
          return result;
        }
        BackupError bakReadErr;
        if (!readFileBytes(bakPath, bakBytes, bakReadErr,
                           /*allowEmpty=*/true)) {
          result.recovered = false;
          result.error = {"RECOVERY_READ_FAILED",
                          "无法读取事务备份文件 " + bakName +
                              "，已保留备份现场以免丢失配置",
                          "Failed to read transaction backup file " + bakName};
          result.messageZh = result.error.messageZh;
          result.messageEn = result.error.messageEn;
          return result;
        }
        if (sha256Hex(bakBytes) != expectedBakHash) {
          result.recovered = false;
          result.error = {"BACKUP_HASH_MISMATCH",
                          "事务备份文件 " + bakName +
                              " 内容哈希与日志不符，已保留现场以免覆盖配置",
                          "Transaction backup file SHA-256 mismatch"};
          result.messageZh = result.error.messageZh;
          result.messageEn = result.error.messageEn;
          return result;
        }
      } else {
        // existedBefore == false：绝不允许仅凭 journal 布尔值删除真实配置。
        // 检查是否存在矛盾的 bak-<idx>.bak，并仅当目标文件当前内容哈希严格等于
        // stage-<idx>.bin 时才允许清理。
        std::error_code bakCheckEc;
        if (fs::exists(fs::symlink_status(backupDir / expectedBakName,
                                          bakCheckEc)) &&
            !bakCheckEc) {
          result.recovered = false;
          result.error = {"INVALID_JOURNAL_ENTRY",
                          "日志声明目标原本不存在但检测到对应备份文件，已保留现场",
                          "Journal claims existedBefore=false but backup file exists"};
          result.messageZh = result.error.messageZh;
          result.messageEn = result.error.messageEn;
          return result;
        }
        std::error_code tgtEc;
        const auto tgtSt = fs::symlink_status(targetPath, tgtEc);
        if (tgtEc && tgtEc != std::errc::no_such_file_or_directory) {
          result.recovered = false;
          result.error = {"RECOVERY_STAT_FAILED",
                          "无法检查目标文件状态，已中止恢复并保留现场",
                          "Failed to stat target file during recovery"};
          result.messageZh = result.error.messageZh;
          result.messageEn = result.error.messageEn;
          return result;
        }
        if (!tgtEc && fs::exists(tgtSt)) {
          if (isSymlinkOrReparse(targetPath)) {
            result.recovered = false;
            result.error = {"SYMLINK_REJECTED",
                            "待清理目标为符号链接/重解析点，已中止恢复并保留现场",
                            "Partial target is a symlink or reparse point"};
            result.messageZh = result.error.messageZh;
            result.messageEn = result.error.messageEn;
            return result;
          }
          std::string curTargetBytes;
          BackupError tgtReadErr;
          if (!readFileBytes(targetPath, curTargetBytes, tgtReadErr,
                             /*allowEmpty=*/true)) {
            result.recovered = false;
            result.error = {"RECOVERY_READ_FAILED",
                            "无法校验待清理目标文件内容，拒绝删除并保留现场",
                            "Failed to read target file to verify staging hash"};
            result.messageZh = result.error.messageZh;
            result.messageEn = result.error.messageEn;
            return result;
          }
          if (sha256Hex(curTargetBytes) != expectedStgHash) {
            result.recovered = false;
            result.error = {"TARGET_STAGING_MISMATCH",
                            "目标文件 " + rel +
                                " 内容与事务暂存文件哈希不符，拒绝删除真实配置并保留现场",
                            "Target file content does not match staging hash; refusing deletion"};
            result.messageZh = result.error.messageZh;
            result.messageEn = result.error.messageEn;
            return result;
          }
          shouldRemovePartial = true;
        }
      }
    }

    entries.push_back({rel, std::move(targetPath), existedBefore, bakName,
                       std::move(bakPath), std::move(bakBytes),
                       shouldRemovePartial});
  }

  if (state == "committed") {
    cleanupTransactionArtifacts(dataDir);
    result.recovered = true;
    result.messageZh = "已清理上次迁移残留的临时事务文件";
    result.messageEn = "Cleaned up committed migration transaction artifacts";
    return result;
  }

  // Phase: executing rollback for state == "committing".
  // All entries have already been verified against staging/backup hashes.
  // Every single entry MUST succeed before cleaning up backup artifacts.
  for (const auto &ve : entries) {
    if (ve.existedBefore) {
      BackupError writeErr;
      if (!atomicWriteFile(ve.targetPath, ve.backupBytes, writeErr)) {
        result.recovered = false;
        result.error = writeErr;
        result.messageZh =
            "恢复原文件 " + ve.rel + " 失败，已保留备份现场：" + writeErr.messageZh;
        result.messageEn =
            "Failed to restore " + ve.rel + "; backup artifacts preserved";
        return result;
      }
      result.restoredFiles.push_back(ve.rel);
    } else if (ve.shouldRemovePartial) {
      std::error_code rmEc;
      if (isSymlinkOrReparse(ve.targetPath)) {
        result.recovered = false;
        result.error = {"SYMLINK_REJECTED",
                        "待清理目标为符号链接/重解析点，已中止恢复并保留现场",
                        "Partial target is a symlink or reparse point"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }
      fs::remove(ve.targetPath, rmEc);
      if (rmEc) {
        result.recovered = false;
        result.error = {"RECOVERY_REMOVE_FAILED",
                        "清理未完成迁移产生的文件失败，已保留备份现场",
                        "Failed to remove partial migration file"};
        result.messageZh = result.error.messageZh;
        result.messageEn = result.error.messageEn;
        return result;
      }
      result.removedPartialFiles.push_back(ve.rel);
    }
  }

  cleanupTransactionArtifacts(dataDir);
  result.recovered = true;
  result.messageZh = "检测到上次配置迁移未完成，已自动回滚并恢复原有配置与数据";
  result.messageEn =
      "Detected an interrupted config migration transaction and automatically "
      "rolled back to the previous state";
  return result;
}

ExportResult exportConfigBackup(const fs::path &dataDir,
                                const fs::path &destPath,
                                const JsonValue *settingsOverride) {
  return exportConfigBackupWithOptions(dataDir, destPath, settingsOverride,
                                       ExportOptions{});
}

ExportResult exportConfigBackupWithOptions(const fs::path &dataDir,
                                           const fs::path &destPath,
                                           const JsonValue *settingsOverride,
                                           const ExportOptions &options) {
  ExportResult result;
  JsonValue settingsVal;

  if (!dataDir.empty() && isSymlinkOrReparse(dataDir)) {
    result.error = {"SYMLINK_REJECTED", "数据目录为符号链接或重解析点，拒绝导出",
                    "Data directory is a symlink or reparse point"};
    return result;
  }

  std::error_code existEc;
  if (settingsOverride != nullptr) {
    if (!settingsOverride->isObject()) {
      result.error = {"INVALID_SETTINGS", "配置数据必须是 JSON 对象",
                      "Settings must be a JSON object"};
      return result;
    }
    settingsVal = *settingsOverride;
  } else if (!dataDir.empty()) {
    fs::path settingsPath;
    if (!isSafeDataSubpath(dataDir, "settings.json", settingsPath)) {
      result.error = {"SYMLINK_REJECTED", "settings.json 路径不安全或为符号链接",
                      "settings.json path is unsafe or a symlink"};
      return result;
    }
    if (fs::exists(settingsPath, existEc) && !existEc) {
      std::string raw;
      if (!readFileBytes(settingsPath, raw, result.error)) {
        return result;
      }
      std::string parseErr;
      if (!parseJsonStrict(raw, settingsVal, &parseErr) ||
          !settingsVal.isObject()) {
        result.error = {"CORRUPTED_SOURCE_SETTINGS",
                        "当前 settings.json 已损坏，拒绝导出以免生成无效备份",
                        "Current settings.json is corrupted; export aborted"};
        return result;
      }
    } else {
      settingsVal = defaultSettingsObject();
    }
  } else {
    settingsVal = defaultSettingsObject();
  }

  std::optional<JsonValue> prefsVal;
  std::error_code prefsEc;
  fs::path prefsPath;
  if (!dataDir.empty() &&
      isSafeDataSubpath(dataDir, "preferences.json", prefsPath) &&
      fs::exists(prefsPath, prefsEc) && !prefsEc) {
    std::string rawPrefs;
    BackupError prefsReadErr;
    if (readFileBytes(prefsPath, rawPrefs, prefsReadErr)) {
      JsonValue parsedPrefs;
      if (parseJsonStrict(rawPrefs, parsedPrefs, nullptr) &&
          parsedPrefs.isObject()) {
        prefsVal = std::move(parsedPrefs);
      }
    }
  }

  // 检测真实邮箱 DPAPI 存储（mail-account.dpapi）：绝不导出密文，仅提取安全元数据并生成重填提示
  bool hasMailboxDpapi = false;
  std::vector<MailboxMetadataEntry> mailboxMeta;
  inspectMailboxDpapi(dataDir, hasMailboxDpapi, mailboxMeta);
  if (hasMailboxDpapi) {
    result.strippedKeys.push_back("mail-account.dpapi");
    ++result.strippedSensitiveCount;
  }

  result.strippedSensitiveCount +=
      stripSensitiveFields(settingsVal, &result.strippedKeys, "settings");
  if (prefsVal.has_value()) {
    result.strippedSensitiveCount +=
        stripSensitiveFields(*prefsVal, &result.strippedKeys, "preferences");
  }

  std::optional<JsonValue> clipboardVal = collectClipboardPayload(
      dataDir, options, result.clipboardEntryCount, result.clipboardImageCount,
      result.skippedImageCount, result.strippedSensitiveCount,
      result.strippedKeys);

  result.strippedCategories = summarizeStrippedCategories(result.strippedKeys);
  result.reenterCredentials =
      buildReenterCredentialHints(settingsVal, result.strippedCategories);

  BackupBundle bundle;
  bundle.schemaVersion = kBackupSchemaVersion;
  bundle.appVersion = std::string(kBackupAppVersion);
  bundle.exportedAt = currentUtcIso8601();
  bundle.settings = std::move(settingsVal);
  bundle.preferences = std::move(prefsVal);
  bundle.clipboard = std::move(clipboardVal);
  bundle.strippedCategories = result.strippedCategories;
  bundle.reenterCredentials = result.reenterCredentials;
  bundle.checksum = computePayloadChecksum(bundle.settings, bundle.preferences,
                                           bundle.clipboard);

  JsonValue::Object root;
  root["schemaVersion"] = JsonValue(bundle.schemaVersion);
  root["appVersion"] = JsonValue(bundle.appVersion);
  root["exportedAt"] = JsonValue(bundle.exportedAt);
  root["checksum"] = JsonValue(bundle.checksum);
  root["settings"] = bundle.settings;
  if (bundle.preferences.has_value()) {
    root["preferences"] = *bundle.preferences;
  }
  if (bundle.clipboard.has_value()) {
    root["clipboard"] = *bundle.clipboard;
  }

  JsonValue::Object meta;
  meta["includesClipboard"] = JsonValue(options.includeClipboard);
  meta["includesClipboardImages"] = JsonValue(options.includeClipboardImages);
  meta["strippedSensitiveCount"] =
      JsonValue(static_cast<double>(result.strippedSensitiveCount));
  JsonValue::Array catArr;
  for (const auto &cat : bundle.strippedCategories) {
    JsonValue::Object co;
    co["category"] = JsonValue(cat.category);
    co["labelZh"] = JsonValue(cat.labelZh);
    co["count"] = JsonValue(static_cast<double>(cat.count));
    catArr.push_back(JsonValue(std::move(co)));
  }
  meta["strippedCategories"] = JsonValue(std::move(catArr));
  JsonValue::Array hintArr;
  for (const auto &h : bundle.reenterCredentials) {
    JsonValue::Object ho;
    ho["id"] = JsonValue(h.id);
    ho["titleZh"] = JsonValue(h.titleZh);
    ho["locationZh"] = JsonValue(h.locationZh);
    ho["reasonZh"] = JsonValue(h.reasonZh);
    hintArr.push_back(JsonValue(std::move(ho)));
  }
  meta["reenterCredentials"] = JsonValue(std::move(hintArr));
  if (!mailboxMeta.empty()) {
    JsonValue::Array mailArr;
    for (const auto &acc : mailboxMeta) {
      JsonValue::Object mo;
      mo["address"] = JsonValue(acc.address);
      if (!acc.server.empty()) {
        mo["server"] = JsonValue(acc.server);
      }
      mailArr.push_back(JsonValue(std::move(mo)));
    }
    meta["mailAccounts"] = JsonValue(std::move(mailArr));
  }
  root["migrationMetadata"] = JsonValue(std::move(meta));

  result.json = serializePrettyJson(JsonValue(std::move(root)));
  if (result.json.size() > kMaxBackupBytes) {
    result.error = {"BACKUP_TOO_LARGE", "导出备份包超过 16 MB 上限",
                    "Exported backup exceeds 16 MB limit"};
    return result;
  }
  if (!destPath.empty()) {
    if (!isSafeExternalBackupPath(destPath, result.error)) {
      return result;
    }
    if (!atomicWriteFile(destPath, result.json, result.error)) {
      return result;
    }
    result.outputPath = destPath;
  }
  result.bundle = std::move(bundle);
  result.success = true;
  return result;
}

bool validateBackupBytes(std::string_view rawBytes, BackupBundle &outBundle,
                         BackupError &outError) {
  if (rawBytes.empty()) {
    outError = {"EMPTY_BACKUP", "备份文件为空", "Backup file is empty"};
    return false;
  }
  if (rawBytes.size() > kMaxBackupBytes) {
    outError = {"BACKUP_TOO_LARGE", "备份文件超过 16 MB 上限",
                "Backup file exceeds 16 MB limit"};
    return false;
  }

  JsonValue root;
  std::string parseErr;
  if (!parseJsonStrict(rawBytes, root, &parseErr)) {
    outError = {"INVALID_JSON", "备份文件 JSON 语法无效或已截断",
                "Backup file is malformed or truncated JSON"};
    return false;
  }
  if (!root.isObject()) {
    outError = {"ROOT_NOT_OBJECT", "备份文件根节点必须是 JSON 对象",
                "Backup root must be a JSON object"};
    return false;
  }

  const auto &obj = root.asObject();

  // 1. schemaVersion validation
  const auto svIt = obj.find("schemaVersion");
  if (svIt == obj.end() || !svIt->second.isNumber()) {
    outError = {"MISSING_SCHEMA_VERSION",
                "备份文件缺少有效的 schemaVersion 字段",
                "Backup is missing a valid schemaVersion"};
    return false;
  }
  const double svRaw = svIt->second.asNumber();
  if (!std::isfinite(svRaw) || svRaw != std::trunc(svRaw) || svRaw < 1.0) {
    outError = {"INVALID_SCHEMA_VERSION", "备份文件 schemaVersion 必须是正整数",
                "Backup schemaVersion must be a positive integer"};
    return false;
  }
  if (svRaw > static_cast<double>(kBackupSchemaVersion)) {
    outError = {
        "UNSUPPORTED_SCHEMA_VERSION",
        "备份文件版本高于当前程序支持的版本，拒绝导入",
        "Backup schema version is newer than supported by this version"};
    return false;
  }
  const int schemaVersion = static_cast<int>(svRaw);

  // 2. appVersion & exportedAt validation
  const auto avIt = obj.find("appVersion");
  if (avIt == obj.end() || !avIt->second.isString() ||
      avIt->second.asString().empty()) {
    outError = {"INVALID_APP_VERSION", "备份文件缺少有效的 appVersion 字段",
                "Backup is missing a valid appVersion"};
    return false;
  }
  const auto eaIt = obj.find("exportedAt");
  if (eaIt == obj.end() || !eaIt->second.isString() ||
      eaIt->second.asString().empty()) {
    outError = {"INVALID_EXPORTED_AT", "备份文件缺少有效的 exportedAt 时间戳",
                "Backup is missing a valid exportedAt timestamp"};
    return false;
  }

  // 3. settings validation
  const auto setIt = obj.find("settings");
  if (setIt == obj.end() || !setIt->second.isObject()) {
    outError = {"MISSING_SETTINGS", "备份文件缺少有效的 settings 对象",
                "Backup is missing a valid settings object"};
    return false;
  }

  // Check critical field types in settings before normalizing (reject blatantly
  // wrong types)
  const auto defaults = defaultSettingsObject();
  const auto &defObj = defaults.asObject();
  for (const auto &[k, v] : setIt->second.asObject()) {
    auto dit = defObj.find(k);
    if (dit == defObj.end())
      continue;
    if (k == "IslandModuleOrder" && (v.isNull() || v.isArray()))
      continue;
    if (dit->second.data.index() != v.data.index()) {
      outError = {"INVALID_FIELD_TYPE", "备份文件字段 " + k + " 类型非法",
                  "Backup field " + k + " has an invalid type"};
      return false;
    }
  }

  // 4. optional preferences validation
  std::optional<JsonValue> prefs;
  if (const auto prefIt = obj.find("preferences");
      prefIt != obj.end() && !prefIt->second.isNull()) {
    if (!prefIt->second.isObject()) {
      outError = {"INVALID_PREFERENCES",
                  "备份文件 preferences 字段必须是 JSON 对象",
                  "Backup preferences must be a JSON object"};
      return false;
    }
    prefs = prefIt->second;
  }

  // 4b. optional clipboard validation (entries + images + path traversal check)
  std::optional<JsonValue> clipboard;
  if (const auto clipIt = obj.find("clipboard");
      clipIt != obj.end() && !clipIt->second.isNull()) {
    if (!validateClipboardPayload(clipIt->second, outError)) {
      return false;
    }
    clipboard = clipIt->second;
  }

  // 5. checksum verification
  const auto csIt = obj.find("checksum");
  if (csIt == obj.end() || !csIt->second.isString() ||
      csIt->second.asString().size() != 64) {
    outError = {"INVALID_CHECKSUM", "备份文件缺少有效的 SHA-256 校验和",
                "Backup is missing a valid SHA-256 checksum"};
    return false;
  }
  const std::string expectedChecksum =
      computePayloadChecksum(setIt->second, prefs, clipboard);
  if (toLowerAscii(csIt->second.asString()) != expectedChecksum) {
    outError = {"CHECKSUM_MISMATCH",
                "备份文件校验和不匹配，文件可能已损坏或被篡改",
                "Backup checksum mismatch; file may be corrupted or tampered"};
    return false;
  }

  // 6. optional migrationMetadata extraction
  std::vector<StrippedCategorySummary> strippedCats;
  std::vector<CredentialHint> hints;
  if (const auto metaIt = obj.find("migrationMetadata");
      metaIt != obj.end() && metaIt->second.isObject()) {
    const auto &mObj = metaIt->second.asObject();
    if (const auto catIt = mObj.find("strippedCategories");
        catIt != mObj.end() && catIt->second.isArray()) {
      for (const auto &c : catIt->second.asArray()) {
        if (!c.isObject())
          continue;
        const auto &co = c.asObject();
        StrippedCategorySummary sum;
        if (co.contains("category") && co.at("category").isString())
          sum.category = co.at("category").asString();
        if (co.contains("labelZh") && co.at("labelZh").isString())
          sum.labelZh = co.at("labelZh").asString();
        if (co.contains("count") && co.at("count").isNumber())
          sum.count = static_cast<std::size_t>(
              std::max(0.0, co.at("count").asNumber()));
        if (!sum.category.empty())
          strippedCats.push_back(std::move(sum));
      }
    }
    if (const auto hIt = mObj.find("reenterCredentials");
        hIt != mObj.end() && hIt->second.isArray()) {
      for (const auto &h : hIt->second.asArray()) {
        if (!h.isObject())
          continue;
        const auto &ho = h.asObject();
        CredentialHint ch;
        if (ho.contains("id") && ho.at("id").isString())
          ch.id = ho.at("id").asString();
        if (ho.contains("titleZh") && ho.at("titleZh").isString())
          ch.titleZh = ho.at("titleZh").asString();
        if (ho.contains("locationZh") && ho.at("locationZh").isString())
          ch.locationZh = ho.at("locationZh").asString();
        if (ho.contains("reasonZh") && ho.at("reasonZh").isString())
          ch.reasonZh = ho.at("reasonZh").asString();
        if (!ch.id.empty() && !ch.titleZh.empty())
          hints.push_back(std::move(ch));
      }
    }
  }

  outBundle.schemaVersion = schemaVersion;
  outBundle.appVersion = avIt->second.asString();
  outBundle.exportedAt = eaIt->second.asString();
  outBundle.checksum = expectedChecksum;
  outBundle.settings = setIt->second;
  outBundle.preferences = std::move(prefs);
  outBundle.clipboard = std::move(clipboard);
  outBundle.strippedCategories = std::move(strippedCats);
  outBundle.reenterCredentials = std::move(hints);
  return true;
}

ImportResult importConfigBackupBytes(const fs::path &dataDir,
                                     std::string_view rawBytes,
                                     int failAfterFileIndex) {
  ImportResult result;
  BackupBundle bundle;
  if (!validateBackupBytes(rawBytes, bundle, result.error)) {
    // Zero-destruction guarantee: existing settings.json, preferences.json, and
    // clipboard files are never touched.
    return result;
  }

  if (dataDir.empty()) {
    result.error = {"INVALID_DATA_DIR", "数据目录路径为空",
                    "Data directory path is empty"};
    return result;
  }
  if (isSymlinkOrReparse(dataDir)) {
    result.error = {"SYMLINK_REJECTED", "数据目录为符号链接或重解析点，拒绝导入",
                    "Data directory is a symlink or reparse point"};
    return result;
  }

  // 导入前若检测到上次残留的未提交事务，先完成回滚恢复；若恢复失败则中止导入并保留现场
  const auto preRec = recoverPendingBackupTransaction(dataDir);
  if (preRec.hadPendingTransaction && !preRec.recovered) {
    result.error = preRec.error.ok()
                       ? BackupError{"PENDING_RECOVERY_FAILED",
                                     "检测到未完成迁移事务且无法安全恢复，已中止本次导入",
                                     "Pending migration transaction could not be safely recovered"}
                       : preRec.error;
    return result;
  }

  std::vector<std::string> importStrippedKeys;
  result.strippedSensitiveCount +=
      stripSensitiveFields(bundle.settings, &importStrippedKeys, "settings");
  if (bundle.preferences.has_value()) {
    result.strippedSensitiveCount += stripSensitiveFields(
        *bundle.preferences, &importStrippedKeys, "preferences");
  }
  if (bundle.clipboard.has_value()) {
    result.strippedSensitiveCount += stripSensitiveFields(
        *bundle.clipboard, &importStrippedKeys, "clipboard");
  }

  JsonValue normalized = normalizeSettingsObject(bundle.settings);
  const auto settingsPath = dataDir / "settings.json";
  const auto rollbackPath = createRollbackSnapshot(dataDir, settingsPath);

  // 组装本次事务涉及的所有目标写入文件（settings / preferences / clipboard）
  struct PlannedFile {
    std::string relativePath;
    std::string bytes;
    std::string backupName;
    bool existedBefore = false;
  };
  std::vector<PlannedFile> plan;
  plan.push_back({"settings.json", serializePrettyJson(normalized), "", false});
  if (bundle.preferences.has_value()) {
    plan.push_back({"preferences.json",
                    serializePrettyJson(*bundle.preferences), "", false});
  }

  std::size_t restoredClipEntries = 0;
  std::size_t restoredClipImages = 0;
  if (bundle.clipboard.has_value() && bundle.clipboard->isObject()) {
    const auto &cObj = bundle.clipboard->asObject();
    if (const auto entIt = cObj.find("entries");
        entIt != cObj.end() && entIt->second.isArray()) {
      restoredClipEntries = entIt->second.asArray().size();
      plan.push_back({"clipboard_history.json",
                      serializePrettyJson(entIt->second), "", false});
    }
    if (const auto imgIt = cObj.find("images");
        imgIt != cObj.end() && imgIt->second.isArray()) {
      for (const auto &img : imgIt->second.asArray()) {
        if (!img.isObject())
          continue;
        const auto &im = img.asObject();
        const std::string name = im.at("name").asString();
        std::string decoded;
        if (!base64DecodeStrict(im.at("dataBase64").asString(), decoded)) {
          result.error = {"CORRUPTED_CLIPBOARD_IMAGE",
                          "剪贴板图片解码失败，原配置完整保留",
                          "Failed to decode clipboard image"};
          return result;
        }
        plan.push_back({"clipboard_images/" + name, std::move(decoded), "",
                        false});
        ++restoredClipImages;
      }
    }
  }

  // 两阶段事务 Phase 1：准备 staging、备份原文件至 .bak、原子写入 committing journal
  fs::path stagingDir;
  fs::path backupDir;
  fs::path journalPath;
  if (!isSafeDataSubpath(dataDir, kMigrationStagingDirName, stagingDir) ||
      !isSafeDataSubpath(dataDir, kMigrationBackupDirName, backupDir) ||
      !isSafeDataSubpath(dataDir, kMigrationJournalFileName, journalPath)) {
    result.error = {"SYMLINK_REJECTED",
                    "迁移事务目录或日志路径不安全（检测到符号链接/重解析点）",
                    "Migration transaction path is unsafe or a reparse point"};
    return result;
  }
  // 预先验证全部目标路径与父目录（如 clipboard_images）不包含任何符号链接/junction/hardlink
  for (const auto &pf : plan) {
    fs::path checkedTarget;
    if (!isAllowedMigrationTarget(pf.relativePath) ||
        !isSafeDataSubpath(dataDir, pf.relativePath, checkedTarget)) {
      result.error = {"UNSAFE_PATH",
                      "迁移目标路径非法或指向符号链接/重解析点，原配置完整保留",
                      "Unsafe migration target path or reparse point detected"};
      return result;
    }
  }
  std::error_code ec;
  fs::create_directories(stagingDir, ec);
  fs::create_directories(backupDir, ec);
  if (ec || isSymlinkOrReparse(stagingDir) || isSymlinkOrReparse(backupDir)) {
    result.error = {"IO_WRITE_FAILED", "无法创建迁移事务暂存目录",
                    "Failed to create migration transaction directory"};
    return result;
  }

  JsonValue::Array journalFiles;
  for (std::size_t i = 0; i < plan.size(); ++i) {
    auto &pf = plan[i];
    fs::path targetPath;
    if (!isSafeDataSubpath(dataDir, pf.relativePath, targetPath)) {
      cleanupTransactionArtifacts(dataDir);
      result.error = {"UNSAFE_PATH", "迁移目标路径非法",
                      "Unsafe migration target path"};
      return result;
    }
    // 1a. 写入 staging 文件并记录内容哈希
    const std::string stageName = "stage-" + std::to_string(i) + ".bin";
    const std::string stageHash = sha256Hex(pf.bytes);
    if (!atomicWriteFile(stagingDir / stageName, pf.bytes, result.error)) {
      cleanupTransactionArtifacts(dataDir);
      return result;
    }
    // 1b. 使用三态 ReadFileResult 严格区分：不存在 / 合法文件（含 0 字节空文件） / 读取失败
    std::string backupHash;
    const ReadFileResult prevRead =
        readFileWithStatus(targetPath, /*allowEmpty=*/true);
    if (prevRead.status == ReadFileStatus::Failed) {
      cleanupTransactionArtifacts(dataDir);
      result.error = prevRead.error.ok()
                         ? BackupError{"BACKUP_READ_FAILED",
                                       "无法备份原有文件 " + pf.relativePath +
                                           "，已中止导入并保留现场",
                                       "Failed to read existing file for backup"}
                         : prevRead.error;
      return result;
    }
    if (prevRead.status == ReadFileStatus::Ok) {
      pf.existedBefore = true;
      pf.backupName = "bak-" + std::to_string(i) + ".bak";
      backupHash = sha256Hex(prevRead.bytes);
      if (!atomicWriteFile(backupDir / pf.backupName, prevRead.bytes,
                           result.error)) {
        cleanupTransactionArtifacts(dataDir);
        return result;
      }
    }
    JsonValue::Object jf;
    jf["relativePath"] = JsonValue(pf.relativePath);
    jf["existedBefore"] = JsonValue(pf.existedBefore);
    jf["backupName"] = JsonValue(pf.backupName);
    jf["backupSha256"] = JsonValue(backupHash);
    jf["stagingName"] = JsonValue(stageName);
    jf["stagingSha256"] = JsonValue(stageHash);
    journalFiles.push_back(JsonValue(std::move(jf)));
  }

  JsonValue::Object journalObj;
  journalObj["version"] = JsonValue(1);
  journalObj["state"] = JsonValue("committing");
  journalObj["startedAt"] = JsonValue(currentUtcIso8601());
  journalObj["files"] = JsonValue(std::move(journalFiles));
  if (!atomicWriteFile(journalPath,
                       serializePrettyJson(JsonValue(std::move(journalObj))),
                       result.error)) {
    cleanupTransactionArtifacts(dataDir);
    return result;
  }

  // 两阶段事务 Phase 2：逐一原子替换目标文件，任何一步失败立即触发回滚
  for (std::size_t i = 0; i < plan.size(); ++i) {
    if (failAfterFileIndex >= 0 &&
        static_cast<int>(i) == failAfterFileIndex) {
      const auto rec = recoverPendingBackupTransaction(dataDir);
      if (!rec.recovered) {
        result.transactionRolledBack = false;
        result.error =
            rec.error.ok()
                ? BackupError{"ROLLBACK_FAILED",
                              "配置迁移中断且回滚失败，已保留事务日志与备份现场",
                              "Migration failed and rollback could not complete; artifacts preserved"}
                : rec.error;
        return result;
      }
      result.error = {"TX_INJECTED_FAILURE",
                      "配置迁移写入中途发生中断，已自动回滚原配置",
                      "Simulated mid-transaction failure; rolled back"};
      result.transactionRolledBack = true;
      return result;
    }
    fs::path targetPath;
    if (!isSafeDataSubpath(dataDir, plan[i].relativePath, targetPath) ||
        !atomicWriteFile(targetPath, plan[i].bytes, result.error)) {
      const auto rec = recoverPendingBackupTransaction(dataDir);
      if (!rec.recovered) {
        result.transactionRolledBack = false;
        result.error =
            rec.error.ok()
                ? BackupError{"ROLLBACK_FAILED",
                              "配置迁移写入失败且回滚失败，已保留事务日志与备份现场",
                              "Migration write failed and rollback could not complete; artifacts preserved"}
                : rec.error;
        return result;
      }
      result.transactionRolledBack = true;
      return result;
    }
  }

  // 事务全部落盘成功，清理 journal 与暂存目录完成提交
  cleanupTransactionArtifacts(dataDir);

  std::string lang = "zh-CN";
  if (const auto it = normalized.asObject().find("Language");
      it != normalized.asObject().end() && it->second.isString()) {
    lang = it->second.asString();
  }

  // 合并导出包中的重填清单与导入侧分析出的重填清单
  auto mergedCats = bundle.strippedCategories;
  auto extraCats = summarizeStrippedCategories(importStrippedKeys);
  mergedCats.insert(mergedCats.end(), extraCats.begin(), extraCats.end());
  auto computedHints = buildReenterCredentialHints(normalized, mergedCats);
  std::set<std::string> seenHintIds;
  std::vector<CredentialHint> finalHints;
  for (const auto &h : bundle.reenterCredentials) {
    if (seenHintIds.insert(h.id).second) {
      finalHints.push_back(h);
    }
  }
  for (const auto &h : computedHints) {
    if (seenHintIds.insert(h.id).second) {
      finalHints.push_back(h);
    }
  }

  result.success = true;
  result.schemaVersion = bundle.schemaVersion;
  result.appVersion = bundle.appVersion;
  result.exportedAt = bundle.exportedAt;
  result.checksum = bundle.checksum;
  result.language = std::move(lang);
  result.rollbackPath = rollbackPath;
  result.normalizedSettings = std::move(normalized);
  result.preferences = std::move(bundle.preferences);
  result.clipboardRestoredCount = restoredClipEntries;
  result.clipboardImageRestoredCount = restoredClipImages;
  result.reenterCredentials = std::move(finalHints);
  return result;
}

ImportResult importConfigBackupFile(const fs::path &dataDir,
                                    const fs::path &srcPath) {
  ImportResult result;
  if (!isSafeExternalBackupPath(srcPath, result.error)) {
    return result;
  }
  std::string raw;
  if (!readFileBytes(srcPath, raw, result.error)) {
    return result;
  }
  return importConfigBackupBytes(dataDir, raw);
}

ResetResult factoryResetConfig(const fs::path &dataDir, bool confirmed) {
  ResetResult result;
  if (!confirmed) {
    result.error = {"CONFIRMATION_REQUIRED",
                    "恢复出厂设置需要二次确认，当前配置未作任何修改",
                    "Explicit confirmation is required before factory reset"};
    return result;
  }
  if (dataDir.empty()) {
    result.error = {"INVALID_DATA_DIR", "数据目录路径为空",
                    "Data directory path is empty"};
    return result;
  }

  const auto settingsPath = dataDir / "settings.json";
  const auto rollbackPath = createRollbackSnapshot(dataDir, settingsPath);

  JsonValue defs = defaultSettingsObject();
  const std::string settingsBytes = serializePrettyJson(defs);
  if (!atomicWriteFile(settingsPath, settingsBytes, result.error)) {
    return result;
  }

  result.success = true;
  result.rollbackPath = rollbackPath;
  result.language = "zh-CN";
  result.defaultSettings = std::move(defs);
  return result;
}

} // namespace island::backup
