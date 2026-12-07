// SPDX-License-Identifier: Apache-2.0
//! Alibaba Cloud BSS account balance from a user-provided read-only access
//! key pair. Fixed official endpoint; no browser, proxy host or redirects.
use super::{metric, money, num, Metric, Value};
use chrono::{DateTime, Utc};
use sha2::{Digest, Sha256};
use std::{
    sync::atomic::{AtomicU64, Ordering},
    time::{SystemTime, UNIX_EPOCH},
};

type Post<'a> = dyn Fn(&str, &[u8], &[(&str, &str)]) -> Result<Value, String> + 'a;

const HOST: &str = "business.aliyuncs.com";
const ACTION: &str = "QueryAccountBalance";
const VERSION: &str = "2017-12-14";
const SIGN_TYPE: &str = "ACS3-HMAC-SHA256";
const SIGNED: &str =
    "content-type;host;x-acs-action;x-acs-content-sha256;x-acs-date;x-acs-signature-nonce;x-acs-version";

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn nonce(now: i64) -> String {
    static SEQ: AtomicU64 = AtomicU64::new(0);
    let seq = SEQ.fetch_add(1, Ordering::Relaxed);
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or_default();
    let seed = format!("{now}:{nanos}:{}:{seq}", std::process::id());
    hex(&Sha256::digest(seed.as_bytes()))[..32].to_string()
}

fn canonical_request(date: &str, nonce: &str, payload: &str) -> String {
    // V3 canonical headers are the x-acs-*, host and content-type headers,
    // sorted by lowercase name. Each line ends in "\n"; the extra "\n" before
    // SignedHeaders is part of the canonical request.
    format!(
        "POST\n/\n\ncontent-type:application/json\nhost:{HOST}\nx-acs-action:{ACTION}\nx-acs-content-sha256:{payload}\nx-acs-date:{date}\nx-acs-signature-nonce:{nonce}\nx-acs-version:{VERSION}\n\n{SIGNED}\n{payload}"
    )
}

/// Returns the payload hash and the Authorization header value.
fn sign(ak: &str, sk: &str, date: &str, nonce: &str, body: &[u8]) -> (String, String) {
    let payload = hex(&Sha256::digest(body));
    let canonical = canonical_request(date, nonce, &payload);
    let to_sign = format!(
        "{SIGN_TYPE}\n{}",
        hex(&Sha256::digest(canonical.as_bytes()))
    );
    let signature = hex(&super::ark::hmac(sk.as_bytes(), to_sign.as_bytes()));
    (
        payload,
        format!("{SIGN_TYPE} Credential={ak},SignedHeaders={SIGNED},Signature={signature}"),
    )
}

fn api_error(doc: &Value) -> Option<&'static str> {
    let code = doc["Code"].as_str().unwrap_or("");
    let success = doc["Success"].as_bool();
    if success != Some(false)
        && matches!(code, "" | "Success" | "success" | "200" | "OK")
    {
        return None;
    }
    if code.starts_with("InvalidAccessKeyId")
        || code.starts_with("SignatureDoesNotMatch")
        || code.starts_with("IncompleteSignature")
        || code.starts_with("Forbidden.AccessKeyDisabled")
    {
        return Some("阿里云凭据无效");
    }
    if code.to_ascii_lowercase().contains("throttling") {
        return Some("HTTP 429");
    }
    Some("阿里云接口拒绝请求")
}

fn balances(doc: &Value) -> Option<Vec<Metric>> {
    let data = doc["Data"].as_object()?;
    let amount = ["AvailableAmount", "AvailableCashAmount"]
        .into_iter()
        .find_map(|key| data.get(key).and_then(num))?;
    let currency = data
        .get("Currency")
        .and_then(Value::as_str)
        .filter(|c| !c.is_empty())
        .unwrap_or("CNY");
    let mut rows = vec![metric("云账户余额", money(amount, currency))];
    if let Some(credit) = data.get("CreditAmount").and_then(num).filter(|n| *n > 0.) {
        rows.push(metric("信用额度", money(credit, currency)));
    }
    Some(rows)
}

pub(super) fn read(
    token: &str,
    now: i64,
    post: &Post<'_>,
) -> Result<(Vec<Metric>, String), String> {
    let (ak, sk) = super::ark::credentials(token).ok_or("阿里云 AK/SK 格式错误")?;
    let at = DateTime::<Utc>::from_timestamp(now, 0).ok_or("本机时间不可用")?;
    let date = at.format("%Y-%m-%dT%H:%M:%SZ").to_string();
    let nonce = nonce(now);
    let body = b"{}";
    let (payload, authorization) = sign(ak, sk, &date, &nonce, body);
    let headers = [
        ("Content-Type", "application/json"),
        ("Accept", "application/json"),
        ("x-acs-action", ACTION),
        ("x-acs-content-sha256", payload.as_str()),
        ("x-acs-date", date.as_str()),
        ("x-acs-signature-nonce", nonce.as_str()),
        ("x-acs-version", VERSION),
        ("Authorization", authorization.as_str()),
    ];
    let doc = post(&format!("https://{HOST}/"), body, &headers)?;
    if let Some(error) = api_error(&doc) {
        return Err(error.into());
    }
    let mut rows = balances(&doc).ok_or("未返回可识别的额度")?;
    for row in &mut rows {
        // A provider-controlled currency string is bounded by `money`, but
        // never let a reflected credential reach the settings pipe either way.
        for secret in [token, ak, sk] {
            row.value = row.value.replace(secret, "••••");
        }
    }
    Ok((rows, String::new()))
}

#[cfg(test)]
mod tests {
    use super::*;

    const DATE: &str = "2024-01-02T03:04:05Z";
    const NONCE: &str = "fixed-nonce-20240102";
    const BODY_HASH: &str = "44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a";
    const EXPECTED_AUTH: &str = "ACS3-HMAC-SHA256 Credential=LTAI_fixture_ak,SignedHeaders=content-type;host;x-acs-action;x-acs-content-sha256;x-acs-date;x-acs-signature-nonce;x-acs-version,Signature=488f968cf4a88b96b8d3480f74108ed13a13deaccb6470714f95183e5937af2e";

    #[test]
    fn acs3_signature_matches_reference_vector() {
        // Reference computed independently with Python's hashlib/hmac.
        let (payload, auth) =
            sign("LTAI_fixture_ak", "fixture_secret_access_key", DATE, NONCE, b"{}");
        assert_eq!(payload, BODY_HASH);
        assert_eq!(
            canonical_request(DATE, NONCE, &payload),
            concat!(
                "POST\n/\n\n",
                "content-type:application/json\n",
                "host:business.aliyuncs.com\n",
                "x-acs-action:QueryAccountBalance\n",
                "x-acs-content-sha256:", BODY_HASH, "\n",
                "x-acs-date:", DATE, "\n",
                "x-acs-signature-nonce:", NONCE, "\n",
                "x-acs-version:2017-12-14\n\n",
                "content-type;host;x-acs-action;x-acs-content-sha256;x-acs-date;x-acs-signature-nonce;x-acs-version\n",
                BODY_HASH
            )
        );
        assert_eq!(auth, EXPECTED_AUTH);
        assert!(!auth.contains("fixture_secret_access_key"));
    }

    #[test]
    fn reads_cny_balance_and_optional_credit_without_windows() {
        let post = |url: &str, body: &[u8], headers: &[(&str, &str)]| {
            assert_eq!(url, "https://business.aliyuncs.com/");
            assert_eq!(body, b"{}");
            let header = |name: &str| headers.iter().find(|(k, _)| *k == name).map(|(_, v)| *v);
            assert_eq!(header("x-acs-action"), Some("QueryAccountBalance"));
            assert_eq!(header("x-acs-version"), Some("2017-12-14"));
            assert_eq!(header("x-acs-content-sha256"), Some(BODY_HASH));
            assert_eq!(header("x-acs-date"), Some("2024-01-02T03:04:05Z"));
            let auth = header("Authorization").unwrap();
            assert!(auth.starts_with("ACS3-HMAC-SHA256 Credential=AK_01/"));
            assert!(!auth.contains("testsecret"));
            assert!(headers.iter().all(|(_, v)| !v.contains("testsecret")));
            Ok(serde_json::json!({
                "RequestId": "fixture",
                "Code": "Success",
                "Success": true,
                "Data": {
                    "AvailableAmount": "12.34",
                    "AvailableCashAmount": "12.00",
                    "CreditAmount": "5.00",
                    "Currency": "CNY"
                }
            }))
        };
        let (rows, plan) = read("AK_01:testsecret", 1_704_164_645, &post).unwrap();
        assert!(plan.is_empty());
        assert_eq!(rows[0].label, "云账户余额");
        assert_eq!(rows[0].value, "¥12.34");
        assert_eq!(rows[0].window, None);
        assert_eq!(rows[0].remaining, None);
        assert!(rows[0].relay_money.is_none());
        assert_eq!(rows[1].label, "信用额度");
        assert_eq!(rows[1].value, "¥5.00");
        assert!(rows.iter().all(|m| m.window.is_none() && m.remaining.is_none()));
    }

    #[test]
    fn falls_back_to_cash_and_defaults_missing_currency_to_cny() {
        let post = |_: &str, _: &[u8], _: &[(&str, &str)]| {
            Ok(serde_json::json!({
                "Code": "Success",
                "Data": {"AvailableCashAmount": "0.50"}
            }))
        };
        let (rows, _) = read("AK_01:testsecret", 1_704_164_645, &post).unwrap();
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].value, "¥0.50");
    }

    #[test]
    fn malformed_and_missing_fields_are_not_zero_balance() {
        for doc in [
            serde_json::json!({"Code": "Success", "Data": {}}),
            serde_json::json!({"Code": "Success"}),
            serde_json::json!({"Code": "Success", "Data": {"AvailableAmount": "not-a-number"}}),
        ] {
            let post = move |_: &str, _: &[u8], _: &[(&str, &str)]| Ok(doc.clone());
            assert_eq!(
                read("AK_01:testsecret", 1_704_164_645, &post).unwrap_err(),
                "未返回可识别的额度"
            );
        }
        let post = |_: &str, _: &[u8], _: &[(&str, &str)]| {
            Ok(serde_json::json!({"Code": "Success", "Data": {"AvailableAmount": "0.00", "Currency": "CNY"}}))
        };
        let (rows, _) = read("AK_01:testsecret", 1_704_164_645, &post).unwrap();
        assert_eq!(rows[0].value, "¥0.00");
    }

    #[test]
    fn api_errors_are_classified_without_leaking_the_secret() {
        for (doc, expected) in [
            (
                serde_json::json!({"Code": "NoPermission", "Message": "denied", "Success": false}),
                "阿里云接口拒绝请求",
            ),
            (
                serde_json::json!({"Code": "Forbidden.RAM", "Message": "denied"}),
                "阿里云接口拒绝请求",
            ),
            (
                serde_json::json!({"Code": "InvalidAccessKeyId.NotFound", "Message": "bad key"}),
                "阿里云凭据无效",
            ),
            (
                serde_json::json!({"Code": "Success", "Data": {"AvailableAmount": "1.00"}, "Success": false}),
                "阿里云接口拒绝请求",
            ),
        ] {
            let post = move |_: &str, _: &[u8], _: &[(&str, &str)]| Ok(doc.clone());
            assert_eq!(
                read("AK_01:testsecret", 1_704_164_645, &post).unwrap_err(),
                expected
            );
        }
        let post = |_: &str, _: &[u8], _: &[(&str, &str)]| {
            Ok(serde_json::json!({"Code": "Success", "Data": {"AvailableAmount": "1.00", "Currency": "CNY"}}))
        };
        assert_eq!(
            read("not-a-pair", 1_704_164_645, &post).unwrap_err(),
            "阿里云 AK/SK 格式错误"
        );
    }
}