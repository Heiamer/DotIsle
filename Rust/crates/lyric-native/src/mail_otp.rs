use base64::Engine;
use serde::Deserialize;
use std::borrow::Cow;

const CONTEXT: &[u8] = b"DotIsle.MailOtp.v1";

#[derive(Deserialize)]
struct Mail<'a> {
    #[serde(borrow)]
    subject: Cow<'a, str>,
    #[serde(borrow)]
    body: Cow<'a, str>,
}

pub fn decode_code(encoded: &str) -> Option<String> {
    if encoded.is_empty() || encoded.len() > 22 * 1024 {
        return None;
    }
    let ciphertext = base64::engine::general_purpose::STANDARD
        .decode(encoded)
        .ok()?;
    crate::dpapi::unprotect(&ciphertext, Some(CONTEXT), |raw| {
        if raw.len() > 12 * 1024 {
            return None;
        }
        let mail: Mail<'_> = serde_json::from_slice(raw).ok()?;
        if mail.subject.chars().count() > 240 || mail.body.chars().count() > 1601 {
            return None;
        }
        crate::verification_code::extract_from_notice("邮箱", &mail.subject, &mail.body)
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_plaintext_malformed_or_oversized_mail() {
        assert!(decode_code("消息验证码是 123456").is_none());
        assert!(decode_code("e30=").is_none());
        assert!(decode_code(&"A".repeat(22 * 1024 + 1)).is_none());
    }
}
