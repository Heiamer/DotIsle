#include "cc/config_backup.h"
#include "cc/i18n.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace dotisle::cc {

namespace {

constexpr std::array<std::string_view, 2> kOptionalManagedWidgetFiles = {
    "widgets.json",
    "desktop_widgets.json",
};

constexpr std::array<std::string_view, 24> kRecognizedSettingsKeys = {
    "AlwaysOnTop",
    "HideIslandWhenFullscreen",
    "Animation",
    "HoverExpand",
    "ClickAnywhereExpand",
    "HideWhenPaused",
    "dockMode",
    "TaskbarModeEnabled",
    "IslandOpacity",
    "CompactWidth",
    "CapsuleCornerRadius",
    "FontSize",
    "IslandMaterial",
    "SettingsTheme",
    "DesktopWidgets",
    "WidgetSystemEnabled",
    "AiQuotaMonitor",
    "AiSessionMonitor",
    "ImAggregator",
    "AutoStart",
    "ControlCenterStartPage",
    "QuickReminderHotkey",
    "ClipboardHotkey",
    "UpdateChannel",
};

std::string formatPlaceholder(std::string tpl, std::string_view token, std::string_view value) {
    std::size_t pos = 0;
    while ((pos = tpl.find(token, pos)) != std::string::npos) {
        tpl.replace(pos, token.size(), value);
        pos += value.size();
    }
    return tpl;
}

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string formatUtcTimestamp(bool compact) {
    const auto now = std::chrono::system_clock::now();
    const auto secs = std::chrono::floor<std::chrono::seconds>(now);
    const auto days = std::chrono::floor<std::chrono::days>(secs);
    const std::chrono::year_month_day ymd{days};
    const std::chrono::hh_mm_ss hms{secs - days};

    const int year = static_cast<int>(ymd.year());
    const unsigned month = static_cast<unsigned>(ymd.month());
    const unsigned day = static_cast<unsigned>(ymd.day());
    const long long hour = hms.hours().count();
    const long long minute = hms.minutes().count();
    const long long second = hms.seconds().count();

    char buf[32]{};
    if (compact) {
        std::snprintf(buf, sizeof(buf), "%04d%02u%02u-%02lld%02lld%02lld", year, month, day, hour, minute, second);
    } else {
        std::snprintf(buf, sizeof(buf), "%04d-%02u-%02uT%02lld:%02lld:%02lldZ", year, month, day, hour, minute, second);
    }
    return std::string(buf);
}

std::atomic<std::uint64_t> gAutoBackupSequence{0};

bool readTextFile(const std::filesystem::path& path, std::string& outText) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    if (ifs.bad()) return false;
    outText = ss.str();
    return true;
}

bool atomicWriteTextFile(const std::filesystem::path& path, std::string_view content) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
    }

    auto tmpPath = path;
    tmpPath += ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmpPath, ec);
            return false;
        }
    }

    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(path, rmEc);
        ec.clear();
        std::filesystem::rename(tmpPath, path, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }
    }
    return true;
}

bool isSafeManagedFilename(std::string_view name) {
    if (name.empty() || name.size() > 64) return false;
    if (name == "." || name == "..") return false;
    if (name.contains('/') || name.contains('\\') || name.contains("..")) {
        return false;
    }
    if (!name.ends_with(".json")) return false;
    for (unsigned char ch : name) {
        if (!(std::isalnum(ch) || ch == '_' || ch == '-' || ch == '.')) {
            return false;
        }
    }
    return true;
}

bool isAutoBackupFilename(std::string_view filename) {
    return filename.starts_with("pre-import-") || filename.starts_with("pre-reset-");
}

bool hasRecognizedSettingsKey(const JsonValue& obj) {
    if (!obj.isObject()) return false;
    for (const auto key : kRecognizedSettingsKeys) {
        if (obj.find(key) != nullptr) return true;
    }
    return false;
}

std::string sanitizePrefix(std::string_view raw) {
    std::string out;
    for (unsigned char ch : raw) {
        if (std::isalnum(ch) || ch == '-' || ch == '_') {
            out.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return out.empty() ? "auto" : out;
}

// Pure C++23 FIPS 180-4 SHA-256 implementation.
constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

constexpr std::uint32_t rotr32(std::uint32_t x, unsigned n) noexcept {
    return (x >> n) | (x << (32u - n));
}

} // namespace

std::string sha256Hex(std::string_view data) {
    std::array<std::uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    const std::uint64_t bitLen = static_cast<std::uint64_t>(data.size()) * 8ULL;
    std::vector<std::uint8_t> msg(data.size());
    for (std::size_t i = 0; i < data.size(); ++i) {
        msg[i] = static_cast<std::uint8_t>(data[i]);
    }
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) {
        msg.push_back(0x00u);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xFFu));
    }

    for (std::size_t offset = 0; offset < msg.size(); offset += 64u) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16u; ++i) {
            w[i] = (static_cast<std::uint32_t>(msg[offset + i * 4u]) << 24u) |
                   (static_cast<std::uint32_t>(msg[offset + i * 4u + 1u]) << 16u) |
                   (static_cast<std::uint32_t>(msg[offset + i * 4u + 2u]) << 8u) |
                   static_cast<std::uint32_t>(msg[offset + i * 4u + 3u]);
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const std::uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }

        std::uint32_t a = h[0];
        std::uint32_t b = h[1];
        std::uint32_t c = h[2];
        std::uint32_t d = h[3];
        std::uint32_t e = h[4];
        std::uint32_t f = h[5];
        std::uint32_t g = h[6];
        std::uint32_t hh = h[7];

        for (std::size_t i = 0; i < 64u; ++i) {
            const std::uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
            const std::uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;

            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (const std::uint32_t word : h) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            out.push_back(kHex[(word >> shift) & 0xFu]);
        }
    }
    return out;
}

std::string currentUtcIso8601() {
    return formatUtcTimestamp(false);
}

std::string suggestBackupFilename() {
    return "dotisle-backup-" + formatUtcTimestamp(true) + ".json";
}

std::filesystem::path backupDirectoryFor(const std::filesystem::path& dataDir) {
    return dataDir / "backups";
}

BackupValidationResult validateBackupJson(std::string_view jsonText) {
    BackupValidationResult res{};
    if (jsonText.empty()) {
        res.error = i18n::tr("cc.backup.err_empty", "备份文件内容为空");
        return res;
    }

    auto parsed = parseJson(jsonText);
    if (!parsed || !parsed->isObject()) {
        res.error = i18n::tr("cc.backup.err_invalid_json", "备份文件不是合法的 JSON 对象");
        return res;
    }

    const bool hasSchemaVersion = parsed->find("schemaVersion") != nullptr;
    const bool hasFiles = parsed->find("files") != nullptr;
    const bool hasApp = parsed->find("app") != nullptr;

    if (hasSchemaVersion || hasFiles || hasApp) {
        // Versioned DotIsle backup envelope
        const auto* ver = parsed->find("schemaVersion");
        if (!ver || !ver->isNumber()) {
            res.error = i18n::tr("cc.backup.err_missing_schema_version", "备份包缺少有效的 schemaVersion 字段");
            return res;
        }
        const int schemaVer = static_cast<int>(std::lround(ver->asNumber()));
        if (schemaVer <= 0 || schemaVer > kConfigBackupSchemaVersion) {
            res.error =
                formatPlaceholder(i18n::tr("cc.backup.err_unsupported_version", "不支持的备份包版本：v{version}"),
                                  "{version}", std::to_string(schemaVer));
            return res;
        }
        res.schemaVersion = schemaVer;

        const auto* app = parsed->find("app");
        if (!app || !app->isString() || app->asString() != kConfigBackupAppName) {
            res.error = i18n::tr("cc.backup.err_app_mismatch", "备份包来源标识不匹配（预期 DotIsle）");
            return res;
        }

        const auto* filesNode = parsed->find("files");
        if (!filesNode || !filesNode->isObject()) {
            res.error = i18n::tr("cc.backup.err_missing_files", "备份包缺少 files 配置映射");
            return res;
        }

        const auto* settingsNode = filesNode->find("settings.json");
        if (!settingsNode || !settingsNode->isObject()) {
            res.error = i18n::tr("cc.backup.err_missing_settings", "备份包缺少有效的 settings.json 配置内容");
            return res;
        }

        for (const auto& [fname, fval] : filesNode->asObject()) {
            if (!isSafeManagedFilename(fname)) {
                res.error = formatPlaceholder(
                    i18n::tr("cc.backup.err_illegal_filename", "备份包包含非法文件名：{file}"), "{file}", fname);
                return res;
            }
            if (!fval.isObject() && !fval.isArray() && !fval.isNull()) {
                res.error = formatPlaceholder(
                    i18n::tr("cc.backup.err_invalid_file_format", "备份包内文件格式无效：{file}"), "{file}", fname);
                return res;
            }
        }

        const auto* checksumNode = parsed->find("checksum");
        if (!checksumNode || !checksumNode->isString() || checksumNode->asString().size() != 64u) {
            res.error = i18n::tr("cc.backup.err_missing_checksum", "备份包缺少有效的 SHA-256 校验和");
            return res;
        }
        const std::string expected = toLowerAscii(checksumNode->asString());
        const std::string actual = sha256Hex(stringifyJson(*filesNode, false));
        if (expected != actual) {
            res.error = i18n::tr("cc.backup.err_checksum_mismatch", "备份包校验和不匹配，文件可能已损坏或被篡改");
            return res;
        }

        if (const auto* expAt = parsed->find("exportedAt"); expAt && expAt->isString()) {
            res.exportedAt = expAt->asString();
        }
        if (const auto* kind = parsed->find("kind"); kind && kind->isString()) {
            res.kind = kind->asString();
        } else {
            res.kind = "manual";
        }
        if (const auto* seqNode = parsed->find("sequence");
            seqNode && seqNode->isNumber() && seqNode->asNumber() >= 0.0) {
            res.sequence = static_cast<std::uint64_t>(std::llround(seqNode->asNumber()));
        }
        res.checksum = actual;
        res.files = *filesNode;
        res.valid = true;
        return res;
    }

    // Raw settings.json compatibility mode
    if (!hasRecognizedSettingsKey(*parsed)) {
        res.error = i18n::tr("cc.backup.err_unrecognized_json", "JSON 文件不是有效的 DotIsle 备份包或 settings.json");
        return res;
    }

    res.valid = true;
    res.isRawSettingsJson = true;
    res.schemaVersion = 0;
    res.kind = "raw";
    res.files = JsonValue::object();
    res.files.set("settings.json", *parsed);
    res.checksum = sha256Hex(stringifyJson(res.files, false));
    return res;
}

BackupValidationResult validateBackupFile(const std::filesystem::path& sourcePath) {
    BackupValidationResult res{};
    if (sourcePath.empty()) {
        res.error = i18n::tr("cc.backup.err_no_source_path", "未指定备份文件路径");
        return res;
    }
    std::string content;
    if (!readTextFile(sourcePath, content)) {
        res.error = formatPlaceholder(i18n::tr("cc.backup.err_read_failed", "无法读取备份文件：{path}"), "{path}",
                                      sourcePath.string());
        return res;
    }
    return validateBackupJson(content);
}

BackupOperationResult exportConfigBackup(const std::filesystem::path& dataDir, const std::filesystem::path& targetPath,
                                         const SettingsStore* fallbackStore, std::string_view kind) {
    BackupOperationResult res{};
    if (dataDir.empty()) {
        res.error = i18n::tr("cc.backup.err_export_empty_data_dir", "数据目录为空，无法导出配置备份");
        return res;
    }
    if (targetPath.empty()) {
        res.error = i18n::tr("cc.backup.err_empty_target_path", "目标备份路径为空");
        return res;
    }

    JsonValue files = JsonValue::object();
    JsonArray sections;

    // 1. Capture Data/settings.json verbatim (lossless unknown keys) or fall back to in-memory store
    const auto settingsPath = dataDir / "settings.json";
    std::string settingsText;
    if (readTextFile(settingsPath, settingsText)) {
        auto parsedSettings = parseJson(settingsText);
        if (!parsedSettings || !parsedSettings->isObject()) {
            res.error = i18n::tr("cc.backup.err_parse_current_settings", "当前 settings.json 无法解析，导出已中止");
            return res;
        }
        files.set("settings.json", std::move(*parsedSettings));
    } else if (fallbackStore != nullptr) {
        SettingsStore copy = *fallbackStore;
        copy.syncToRaw();
        files.set("settings.json", copy.raw());
    } else {
        SettingsStore defaults{};
        files.set("settings.json", defaults.raw());
    }
    sections.emplace_back("settings");

    // 2. Auto-discover optional managed desktop widget config files under Data/
    bool hasExtraWidgets = false;
    std::error_code ec;
    for (const auto fname : kOptionalManagedWidgetFiles) {
        const auto candidate = dataDir / std::string(fname);
        if (!std::filesystem::is_regular_file(candidate, ec)) continue;
        std::string extraText;
        if (!readTextFile(candidate, extraText)) continue;
        if (auto parsedExtra = parseJson(extraText);
            parsedExtra && (parsedExtra->isObject() || parsedExtra->isArray())) {
            files.set(fname, std::move(*parsedExtra));
            hasExtraWidgets = true;
        }
    }
    if (hasExtraWidgets) {
        sections.emplace_back("widgets");
    }

    const std::string exportedAt = currentUtcIso8601();
    const std::uint64_t exportSeq = ++gAutoBackupSequence;
    const std::string checksum = sha256Hex(stringifyJson(files, false));

    JsonValue envelope = JsonValue::object();
    envelope.set("schemaVersion", kConfigBackupSchemaVersion);
    envelope.set("app", std::string(kConfigBackupAppName));
    envelope.set("appVersion", std::string(DOTISLE_VERSION_STR));
    envelope.set("kind", kind.empty() ? std::string("manual") : std::string(kind));
    envelope.set("exportedAt", exportedAt);
    envelope.set("sequence", static_cast<double>(exportSeq));
    envelope.set("checksumAlgorithm", "sha256");
    envelope.set("checksum", checksum);
    envelope.set("sections", JsonValue(std::move(sections)));
    envelope.set("files", std::move(files));

    const std::string payload = stringifyJson(envelope, true) + "\n";
    if (!atomicWriteTextFile(targetPath, payload)) {
        res.error = formatPlaceholder(i18n::tr("cc.backup.err_write_failed", "写入备份文件失败：{path}"), "{path}",
                                      targetPath.string());
        return res;
    }

    res.success = true;
    res.backupPath = targetPath;
    res.backupCountAfter = listBackups(dataDir).size();
    res.message = formatPlaceholder(i18n::tr("cc.runtime.backup_export_ok", "配置备份已导出至 {file}"), "{file}",
                                    targetPath.filename().string());
    return res;
}

std::size_t pruneAutoBackups(const std::filesystem::path& dataDir, std::size_t maxAutoBackups) {
    if (dataDir.empty()) return 0;
    auto all = listBackups(dataDir);
    std::vector<BackupEntryInfo> autoEntries;
    for (auto& entry : all) {
        if (entry.isAutoBackup) {
            autoEntries.push_back(std::move(entry));
        }
    }
    if (autoEntries.size() <= maxAutoBackups) return 0;

    std::size_t removed = 0;
    std::error_code ec;
    for (std::size_t i = maxAutoBackups; i < autoEntries.size(); ++i) {
        if (std::filesystem::remove(autoEntries[i].path, ec) && !ec) {
            ++removed;
        }
    }
    return removed;
}

BackupOperationResult createAutoBackup(const std::filesystem::path& dataDir, std::string_view kindPrefix,
                                       const SettingsStore* fallbackStore, std::size_t maxAutoBackups) {
    BackupOperationResult res{};
    if (dataDir.empty()) {
        res.error = i18n::tr("cc.backup.err_auto_empty_data_dir", "数据目录为空，无法创建自动保护备份");
        return res;
    }
    const std::string prefix = sanitizePrefix(kindPrefix);
    const auto seq = ++gAutoBackupSequence;
    char seqBuf[16]{};
    std::snprintf(seqBuf, sizeof(seqBuf), "%04llu", static_cast<unsigned long long>(seq % 10000ULL));

    const std::string filename = prefix + "-" + formatUtcTimestamp(true) + "-" + std::string(seqBuf) + ".json";
    const auto targetPath = backupDirectoryFor(dataDir) / filename;

    res = exportConfigBackup(dataDir, targetPath, fallbackStore, prefix);
    if (!res.success) return res;

    if (maxAutoBackups > 0) {
        pruneAutoBackups(dataDir, maxAutoBackups);
    }
    res.backupCountAfter = listBackups(dataDir).size();
    return res;
}

std::vector<BackupEntryInfo> listBackups(const std::filesystem::path& dataDir) {
    std::vector<BackupEntryInfo> out;
    if (dataDir.empty()) return out;

    const auto dir = backupDirectoryFor(dataDir);
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return out;

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const auto path = entry.path();
        if (path.extension() != ".json") continue;

        BackupEntryInfo info{};
        info.path = path;
        info.filename = path.filename().string();
        info.isAutoBackup = isAutoBackupFilename(info.filename);
        info.fileSize = entry.file_size(ec);
        if (ec) info.fileSize = 0;

        const auto validation = validateBackupFile(path);
        info.valid = validation.valid;
        info.exportedAt = validation.exportedAt;
        info.kind = validation.kind;
        info.sequence = validation.sequence;
        out.push_back(std::move(info));
    }

    // Sort newest first: exportedAt descending, then monotonic sequence descending, then filename descending
    std::sort(out.begin(), out.end(), [](const BackupEntryInfo& a, const BackupEntryInfo& b) {
        if (a.exportedAt != b.exportedAt) return a.exportedAt > b.exportedAt;
        if (a.sequence != b.sequence) return a.sequence > b.sequence;
        return a.filename > b.filename;
    });
    return out;
}

BackupOperationResult importConfigBackup(const std::filesystem::path& dataDir, const std::filesystem::path& sourcePath,
                                         SettingsStore& store, std::size_t maxAutoBackups) {
    BackupOperationResult res{};
    if (dataDir.empty()) {
        res.error = i18n::tr("cc.backup.err_import_empty_data_dir", "数据目录为空，无法导入配置");
        return res;
    }

    const auto validation = validateBackupFile(sourcePath);
    if (!validation.valid) {
        res.error = validation.error;
        return res;
    }

    // 1. Create automatic pre-import rollback protection backup before mutating disk
    const auto rollback = createAutoBackup(dataDir, "pre-import", &store, maxAutoBackups);
    if (!rollback.success) {
        res.error = formatPlaceholder(
            i18n::tr("cc.backup.err_pre_import_rollback_failed", "导入前创建回滚保护备份失败：{error}"), "{error}",
            rollback.error);
        return res;
    }
    res.backupPath = rollback.backupPath;
    res.restoredFromPath = sourcePath;

    // 2. Atomically write Data/settings.json
    const auto* settingsObj = validation.files.find("settings.json");
    if (!settingsObj || !settingsObj->isObject()) {
        res.error = i18n::tr("cc.backup.err_import_missing_settings", "备份文件中缺少有效的 settings.json");
        return res;
    }
    const auto settingsPath = dataDir / "settings.json";
    const std::string settingsPayload = stringifyJson(*settingsObj, true) + "\n";
    if (!atomicWriteTextFile(settingsPath, settingsPayload)) {
        res.error = i18n::tr("cc.backup.err_atomic_write_settings", "原子写入 settings.json 失败");
        return res;
    }
    res.restoredFiles.emplace_back("settings.json");

    // 3. Restore optional managed desktop widget files
    std::error_code ec;
    for (const auto fname : kOptionalManagedWidgetFiles) {
        const auto dst = dataDir / std::string(fname);
        if (const auto* fval = validation.files.find(fname); fval != nullptr && !fval->isNull()) {
            const std::string extraPayload = stringifyJson(*fval, true) + "\n";
            if (!atomicWriteTextFile(dst, extraPayload)) {
                res.error = formatPlaceholder(i18n::tr("cc.backup.err_atomic_write_file", "原子写入 {file} 失败"),
                                              "{file}", fname);
                return res;
            }
            res.restoredFiles.emplace_back(fname);
        } else if (!validation.isRawSettingsJson && std::filesystem::is_regular_file(dst, ec)) {
            std::filesystem::remove(dst, ec);
        }
    }

    // 4. Refresh in-memory SettingsStore cleanly (zero stale fields, lossless unknown keys)
    SettingsStore fresh{};
    if (!fresh.loadFromFile(settingsPath)) {
        res.error = i18n::tr("cc.backup.err_reload_settings_failed", "配置已写入磁盘，但重新加载 settings.json 失败");
        return res;
    }
    store = std::move(fresh);

    res.success = true;
    res.backupCountAfter = listBackups(dataDir).size();
    res.message = formatPlaceholder(i18n::tr("cc.backup.msg_imported", "已导入配置（回滚保护备份：{file}）"), "{file}",
                                    res.backupPath.filename().string());
    return res;
}

BackupOperationResult resetConfigToDefaults(const std::filesystem::path& dataDir, SettingsStore& store,
                                            std::size_t maxAutoBackups) {
    BackupOperationResult res{};
    if (dataDir.empty()) {
        res.error = i18n::tr("cc.backup.err_reset_empty_data_dir", "数据目录为空，无法恢复默认配置");
        return res;
    }

    // 1. Create automatic pre-reset rollback protection backup
    const auto rollback = createAutoBackup(dataDir, "pre-reset", &store, maxAutoBackups);
    if (!rollback.success) {
        res.error = formatPlaceholder(
            i18n::tr("cc.backup.err_pre_reset_rollback_failed", "恢复默认前创建保护备份失败：{error}"), "{error}",
            rollback.error);
        return res;
    }
    res.backupPath = rollback.backupPath;

    // 2. Write clean factory defaults to Data/settings.json atomically
    SettingsStore cleanDefaults{};
    const auto settingsPath = dataDir / "settings.json";
    if (!cleanDefaults.saveToFile(settingsPath)) {
        res.error = i18n::tr("cc.backup.err_write_default_settings", "写入出厂默认 settings.json 失败");
        return res;
    }
    res.restoredFiles.emplace_back("settings.json");

    // 3. Clean managed desktop widget layout files
    std::error_code ec;
    for (const auto fname : kOptionalManagedWidgetFiles) {
        const auto dst = dataDir / std::string(fname);
        if (std::filesystem::is_regular_file(dst, ec)) {
            std::filesystem::remove(dst, ec);
            res.restoredFiles.emplace_back(fname);
        }
    }

    store = std::move(cleanDefaults);
    res.success = true;
    res.backupCountAfter = listBackups(dataDir).size();
    res.message = formatPlaceholder(i18n::tr("cc.backup.msg_reset_defaults", "已恢复出厂默认配置（保护备份：{file}）"),
                                    "{file}", res.backupPath.filename().string());
    return res;
}

BackupOperationResult restoreLatestBackup(const std::filesystem::path& dataDir, SettingsStore& store,
                                          std::size_t maxAutoBackups) {
    BackupOperationResult res{};
    if (dataDir.empty()) {
        res.error = i18n::tr("cc.backup.err_restore_empty_data_dir", "数据目录为空，无法恢复最近备份");
        return res;
    }

    const auto entries = listBackups(dataDir);
    const BackupEntryInfo* latestValid = nullptr;
    for (const auto& entry : entries) {
        if (entry.valid) {
            latestValid = &entry;
            break;
        }
    }
    if (latestValid == nullptr) {
        res.error = i18n::tr("cc.backup.err_no_history_backup", "未找到可用的历史备份文件");
        return res;
    }

    res = importConfigBackup(dataDir, latestValid->path, store, maxAutoBackups);
    if (res.success) {
        res.message = formatPlaceholder(i18n::tr("cc.backup.msg_restored_latest", "已恢复最近备份 {file}"), "{file}",
                                        latestValid->filename);
    }
    return res;
}

} // namespace dotisle::cc
