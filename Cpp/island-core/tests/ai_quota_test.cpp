#include "ai_quota_catalog.h"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <string_view>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

using namespace island::ai_quota;

const std::wstring kValidId = L"0123456789abcdef0123456789abcdef";

void testRegistryInvariants() {
    CHECK(kRegistry.size() == 41);

    std::set<std::wstring> seenIds;
    int localCount = 0;
    int profileCount = 0;
    int implementedExternalCount = 0;
    int unimplementedCount = 0;

    for (const auto& item : kRegistry) {
        CHECK(item.id != nullptr && std::wstring_view(item.id).size() > 0);
        CHECK(item.name != nullptr && std::wstring_view(item.name).size() > 0);
        CHECK(item.mode != nullptr && std::wstring_view(item.mode).size() > 0);
        CHECK(item.authKind != nullptr && isValidAuthKind(item.authKind));
        CHECK(item.localSettingKey != nullptr);

        // 唯一 ID 校验
        CHECK(seenIds.insert(std::wstring(item.id)).second);

        const std::wstring_view mode(item.mode);
        const std::wstring_view auth(item.authKind);
        const std::wstring_view localKey(item.localSettingKey);

        if (item.supportsLocalToggle) {
            CHECK(mode == L"local");
            CHECK(!localKey.empty());
            CHECK(!item.requiresDpapi);
            CHECK(auth == L"none");
            CHECK(item.samplerImplemented);
            ++localCount;
        } else {
            CHECK(localKey.empty());
            CHECK(mode != L"local");
            if (item.samplerImplemented) {
                // 所有已实现外部采样器均必须通过 DPAPI 凭据认证，绝不允许无凭据死循环
                CHECK(item.requiresDpapi);
                CHECK(auth == L"token");
                ++implementedExternalCount;
            } else {
                ++unimplementedCount;
            }
        }

        if (mode == L"profile") {
            // 其余 14 个 profile 项当前无原生采样器，如实标为 samplerImplemented == false
            CHECK(!item.supportsLocalToggle);
            CHECK(!item.samplerImplemented);
            CHECK(!item.requiresDpapi);
            CHECK(auth == L"none");
            ++profileCount;
        }
    }

    CHECK(localCount == 4);
    CHECK(profileCount == 14);
    CHECK(implementedExternalCount == 5);
    CHECK(unimplementedCount == 41 - localCount - implementedExternalCount);

    // 重点验证 Cursor 能力元数据
    const auto* cursor = findProvider(L"cursor");
    CHECK(cursor != nullptr);
    CHECK(std::wstring_view(cursor->mode) == L"local");
    CHECK(std::wstring_view(cursor->authKind) == L"none");
    CHECK(!cursor->requiresDpapi);
    CHECK(cursor->supportsLocalToggle);
    CHECK(std::wstring_view(cursor->localSettingKey) == L"cursor");
    CHECK(cursor->samplerImplemented);
    CHECK(cursor->suggestedAgent != nullptr && std::wstring_view(cursor->suggestedAgent) == L"cursor");

    // 重点验证 5 个已实现外部采样器
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"newapi", L"sub2api"}) {
        const auto* info = findProvider(id);
        CHECK(info != nullptr);
        CHECK(info->samplerImplemented);
        CHECK(info->requiresDpapi);
        CHECK(!info->supportsLocalToggle);
        CHECK(std::wstring_view(info->authKind) == L"token");
    }

    CHECK(findProvider(L"unknown-provider") == nullptr);
}

void testValidateProfileRejectsInvalidLocalAndUnimplemented() {
    // 1. 拒绝所有本机开关来源（包括 cursor）
    for (const wchar_t* id : {L"codex", L"claude", L"antigravity", L"cursor"}) {
        const auto res = validateProfileInput({kValidId, id, L"", L"Test"});
        CHECK(!res.ok);
        CHECK(!res.error.empty());
    }

    // 2. 拒绝全部 14 个未实现 profile 来源以及其他未实现来源
    for (const auto& item : kRegistry) {
        if (!item.samplerImplemented) {
            const auto res = validateProfileInput({kValidId, item.id, L"https://example.com", L"Test"});
            CHECK(!res.ok);
            CHECK(!res.error.empty());
        }
    }

    // 3. 接受全部已实现外部来源
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform"}) {
        const auto res = validateProfileInput({kValidId, id, L"", L"My Key"});
        CHECK(res.ok);
        CHECK(res.error.empty());
    }
    for (const wchar_t* id : {L"newapi", L"sub2api"}) {
        CHECK(validateProfileInput({kValidId, id, L"https://relay.example.com", L"Relay"}).ok);
        CHECK(validateProfileInput({kValidId, id, L"https://relay.example.com:8443/v1", L"Relay Port"}).ok);
        // 缺少或非法/明文/SSRF 中转站地址必须拦截
        CHECK(!validateProfileInput({kValidId, id, L"", L"Relay"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"ftp://relay.example.com", L"Relay"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"http://relay.example.com", L"Plaintext HTTP"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"http://127.0.0.1:8080", L"Local Relay"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://127.0.0.1:8443", L"Loopback HTTPS"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://169.254.169.254", L"Cloud Metadata"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://[::1]", L"IPv6 Loopback"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://user:pass@relay.example.com", L"Userinfo"}).ok);
        // 禁止在配置载荷中明文传递凭据
        CHECK(!validateProfileInput({kValidId, id, L"https://relay.example.com", L"Relay", true}).ok);
    }

    // 4. 非法 ID / 未知 provider / 超长名称拦截
    CHECK(!validateProfileInput({L"short", L"deepseek", L"", L""}).ok);
    CHECK(!validateProfileInput({L"0123456789ABCDEF0123456789ABCDEF", L"deepseek", L"", L""}).ok);
    CHECK(!validateProfileInput({kValidId, L"nonexistent", L"", L""}).ok);
    CHECK(!validateProfileInput({kValidId, L"deepseek", L"", std::wstring(51, L'a')}).ok);
    CHECK(validateProfileInput({kValidId, L"deepseek", L"", std::wstring(50, L'a')}).ok);
}

void testCleanUpgradeAndMissingDpapiDecisions() {
    // 全新安装（clean-install）：已实现来源但未写 DPAPI 文件 -> 必须报缺少凭据，绝不伪造已连接
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"newapi", L"sub2api"}) {
        const auto missing = decideExternalSample(id, false);
        CHECK(missing.action == ExternalSampleAction::MissingCredential);
        CHECK(std::wstring_view(missing.status) == L"未配置凭据或需重新登录");

        const auto ready = decideExternalSample(id, true);
        CHECK(ready.action == ExternalSampleAction::RunSampler);
    }

    // 升级迁移（upgrade）：旧 settings.json 若残留 cursor 在 AiQuotaSources -> 提示已迁移至本机开关
    const auto migratedCursor = decideExternalSample(L"cursor", false);
    CHECK(migratedCursor.action == ExternalSampleAction::UseLocalToggle);
    CHECK(std::wstring_view(migratedCursor.status) == L"已迁移至本机开关");

    // 升级迁移（upgrade）：旧 settings.json 若残留未实现 profile（如 commandcode / dsh）-> 明确返回待原生转译
    for (const wchar_t* id : {L"commandcode", L"dsh", L"zcode", L"trae", L"doubao", L"glm-cn", L"custom"}) {
        const auto dNoCred = decideExternalSample(id, false);
        CHECK(dNoCred.action == ExternalSampleAction::NotImplemented);
        CHECK(std::wstring_view(dNoCred.status) == L"待原生转译");

        const auto dWithCred = decideExternalSample(id, true);
        CHECK(dWithCred.action == ExternalSampleAction::NotImplemented);
        CHECK(std::wstring_view(dWithCred.status) == L"待原生转译");
    }

    // 损坏或未知 provider 配置 -> 明确返回不支持的来源类型
    const auto unknown = decideExternalSample(L"corrupt-provider-id", false);
    CHECK(unknown.action == ExternalSampleAction::UnsupportedProvider);
    CHECK(std::wstring_view(unknown.status) == L"不支持的来源类型");
}

} // namespace

int main() {
    testRegistryInvariants();
    testValidateProfileRejectsInvalidLocalAndUnimplemented();
    testCleanUpgradeAndMissingDpapiDecisions();
    std::printf("ai_quota_test PASS\n");
    return 0;
}
