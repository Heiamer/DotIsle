#!/usr/bin/env python3
"""Sign and verify DotIsle OTA SHA-256 manifests with ECDSA P-256 (SHA-256).

Produces detached signature files in the `dotisle-sig-v1` text format using
IEEE P1363 raw 64-byte (r || s) signatures encoded in standard Base64, matching
Windows CNG BCryptVerifySignature(BCRYPT_ECDSA_P256_ALGORITHM) in
Cpp/island-core/src/updater_security.h.

Uses Python's `cryptography` package when available and falls back to the
`openssl` CLI so it works on stock Python 3.12 installations (Windows and Linux).
"""

from __future__ import annotations

import argparse
import base64
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SIG_FORMAT_HEADER = "dotisle-sig-v1"
SIG_ALGORITHM = "ecdsa-p256-sha256"
DEFAULT_KEY_ID = "dotisle-ota-2026-primary"
EPHEMERAL_KEY_ID = "dotisle-ota-ephemeral"
DEFAULT_PINNED_HEADER = Path("Cpp/island-core/src/updater_security.h")
P256_FIELD_BYTES = 32


def _read_der_length(data: bytes, offset: int) -> tuple[int, int]:
    if offset >= len(data):
        raise ValueError("Truncated DER length")
    first = data[offset]
    offset += 1
    if first < 0x80:
        return first, offset
    count = first & 0x7F
    if count == 0 or offset + count > len(data):
        raise ValueError("Invalid DER length")
    length = int.from_bytes(data[offset : offset + count], "big")
    return length, offset + count


def der_signature_to_p1363(der: bytes) -> bytes:
    """Convert an ASN.1 DER ECDSA signature to 64-byte IEEE P1363 (r || s)."""
    if not der or der[0] != 0x30:
        raise ValueError("Expected DER SEQUENCE for ECDSA signature")
    seq_len, pos = _read_der_length(der, 1)
    if pos + seq_len != len(der):
        raise ValueError("DER SEQUENCE length mismatch")

    parts: list[bytes] = []
    for _ in range(2):
        if pos >= len(der) or der[pos] != 0x02:
            raise ValueError("Expected DER INTEGER for ECDSA component")
        int_len, pos = _read_der_length(der, pos + 1)
        if pos + int_len > len(der) or int_len == 0:
            raise ValueError("Invalid DER INTEGER length")
        raw = der[pos : pos + int_len]
        pos += int_len
        raw = raw.lstrip(b"\x00")
        if len(raw) > P256_FIELD_BYTES:
            raise ValueError("ECDSA component exceeds 32 bytes")
        parts.append(raw.rjust(P256_FIELD_BYTES, b"\x00"))
    if pos != len(der):
        raise ValueError("Trailing bytes in DER signature")
    return parts[0] + parts[1]


def p1363_signature_to_der(raw_sig: bytes) -> bytes:
    """Convert a 64-byte IEEE P1363 (r || s) ECDSA signature to ASN.1 DER."""
    if len(raw_sig) != P256_FIELD_BYTES * 2:
        raise ValueError(f"Expected 64-byte P1363 signature, got {len(raw_sig)} bytes")

    def encode_int(component: bytes) -> bytes:
        trimmed = component.lstrip(b"\x00") or b"\x00"
        if trimmed[0] & 0x80:
            trimmed = b"\x00" + trimmed
        return bytes([0x02, len(trimmed)]) + trimmed

    body = encode_int(raw_sig[:P256_FIELD_BYTES]) + encode_int(raw_sig[P256_FIELD_BYTES:])
    return bytes([0x30, len(body)]) + body


def _find_openssl() -> str:
    exe = shutil.which("openssl")
    if exe:
        return exe
    for candidate in (
        r"C:\Program Files\Git\usr\bin\openssl.exe",
        r"C:\Program Files\OpenSSL-Win64\bin\openssl.exe",
    ):
        if Path(candidate).is_file():
            return candidate
    raise RuntimeError("openssl executable not found in PATH")


def _extract_uncompressed_xy_from_spki_pem(pub_pem: bytes) -> bytes:
    lines = [
        line.strip()
        for line in pub_pem.decode("ascii").splitlines()
        if line.strip() and not line.strip().startswith("-----")
    ]
    der = base64.b64decode("".join(lines))
    # Standard P-256 SubjectPublicKeyInfo ends with BIT STRING: 03 42 00 04 <X:32> <Y:32>
    if len(der) < 65 or der[-65] != 0x04:
        raise ValueError("Unsupported P-256 public key PEM (expected uncompressed EC point)")
    return der[-64:]


def _spki_pem_from_uncompressed_xy(xy: bytes) -> bytes:
    if len(xy) != 64:
        raise ValueError(f"Expected 64-byte uncompressed P-256 X||Y, got {len(xy)} bytes")
    # ASN.1 DER prefix for id-ecPublicKey + prime256v1 + BIT STRING(65 bytes, 0 unused bits) + 0x04
    spki_prefix = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d03010703420004")
    der = spki_prefix + xy
    b64 = base64.b64encode(der).decode("ascii")
    wrapped = "\n".join(b64[i : i + 64] for i in range(0, len(b64), 64))
    return f"-----BEGIN PUBLIC KEY-----\n{wrapped}\n-----END PUBLIC KEY-----\n".encode("ascii")


def generate_keypair_pem() -> tuple[bytes, bytes, str]:
    """Generate a new ECDSA P-256 keypair.

    Returns (private_key_pem, public_key_pem, pubkey_xy_hex).
    """
    try:
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        private_key = ec.generate_private_key(ec.SECP256R1())
        priv_pem = private_key.private_bytes(
            encoding=serialization.Encoding.PEM,
            format=serialization.PrivateFormat.PKCS8,
            encryption_algorithm=serialization.NoEncryption(),
        )
        pub_key = private_key.public_key()
        pub_pem = pub_key.public_bytes(
            encoding=serialization.Encoding.PEM,
            format=serialization.PublicFormat.SubjectPublicKeyInfo,
        )
        nums = pub_key.public_numbers()
        xy = nums.x.to_bytes(32, "big") + nums.y.to_bytes(32, "big")
        return priv_pem, pub_pem, xy.hex()
    except ImportError:
        openssl = _find_openssl()
        with tempfile.TemporaryDirectory(prefix="dotisle-keygen-") as tmp:
            priv_path = Path(tmp) / "priv.pem"
            pub_path = Path(tmp) / "pub.pem"
            subprocess.run(
                [openssl, "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", str(priv_path)],
                check=True,
                capture_output=True,
            )
            subprocess.run(
                [openssl, "pkey", "-in", str(priv_path), "-pubout", "-out", str(pub_path)],
                check=True,
                capture_output=True,
            )
            priv_pem = priv_path.read_bytes()
            pub_pem = pub_path.read_bytes()
            xy = _extract_uncompressed_xy_from_spki_pem(pub_pem)
            return priv_pem, pub_pem, xy.hex()


def public_key_xy_hex_from_private_pem(priv_pem: bytes) -> str:
    """Derive 128-char lowercase hex (X || Y) from a P-256 private key PEM."""
    try:
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        key = serialization.load_pem_private_key(priv_pem, password=None)
        if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
            raise ValueError("Private key must be ECDSA P-256 (SECP256R1)")
        nums = key.public_key().public_numbers()
        return (nums.x.to_bytes(32, "big") + nums.y.to_bytes(32, "big")).hex()
    except ImportError:
        openssl = _find_openssl()
        with tempfile.TemporaryDirectory(prefix="dotisle-pub-") as tmp:
            priv_path = Path(tmp) / "priv.pem"
            pub_path = Path(tmp) / "pub.pem"
            priv_path.write_bytes(priv_pem)
            subprocess.run(
                [openssl, "pkey", "-in", str(priv_path), "-pubout", "-out", str(pub_path)],
                check=True,
                capture_output=True,
            )
            return _extract_uncompressed_xy_from_spki_pem(pub_path.read_bytes()).hex()


def public_key_xy_hex_from_public_pem(pub_pem: bytes) -> str:
    """Extract 128-char lowercase hex (X || Y) from a P-256 public key PEM."""
    return _extract_uncompressed_xy_from_spki_pem(pub_pem).hex()


def sign_bytes_p1363(data: bytes, priv_pem: bytes) -> bytes:
    """Sign raw bytes with ECDSA P-256 + SHA-256 and return 64-byte r || s."""
    try:
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        key = serialization.load_pem_private_key(priv_pem, password=None)
        if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
            raise ValueError("Private key must be ECDSA P-256 (SECP256R1)")
        der_sig = key.sign(data, ec.ECDSA(hashes.SHA256()))
        return der_signature_to_p1363(der_sig)
    except ImportError:
        openssl = _find_openssl()
        with tempfile.TemporaryDirectory(prefix="dotisle-sign-") as tmp:
            priv_path = Path(tmp) / "priv.pem"
            msg_path = Path(tmp) / "msg.bin"
            sig_path = Path(tmp) / "sig.der"
            priv_path.write_bytes(priv_pem)
            msg_path.write_bytes(data)
            subprocess.run(
                [openssl, "dgst", "-sha256", "-sign", str(priv_path), "-out", str(sig_path), str(msg_path)],
                check=True,
                capture_output=True,
            )
            return der_signature_to_p1363(sig_path.read_bytes())


def verify_bytes_p1363(data: bytes, raw_sig: bytes, pubkey_xy_hex: str) -> bool:
    """Verify a 64-byte r || s ECDSA P-256 + SHA-256 signature against a hex X||Y public key."""
    if len(raw_sig) != 64:
        return False
    try:
        xy = bytes.fromhex(pubkey_xy_hex.strip())
    except ValueError:
        return False
    if len(xy) != 64:
        return False

    der_sig = p1363_signature_to_der(raw_sig)
    pub_pem = _spki_pem_from_uncompressed_xy(xy)
    try:
        from cryptography.exceptions import InvalidSignature
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        pub_key = serialization.load_pem_public_key(pub_pem)
        if not isinstance(pub_key, ec.EllipticCurvePublicKey):
            return False
        try:
            pub_key.verify(der_sig, data, ec.ECDSA(hashes.SHA256()))
            return True
        except InvalidSignature:
            return False
    except ImportError:
        openssl = _find_openssl()
        with tempfile.TemporaryDirectory(prefix="dotisle-verify-") as tmp:
            pub_path = Path(tmp) / "pub.pem"
            msg_path = Path(tmp) / "msg.bin"
            sig_path = Path(tmp) / "sig.der"
            pub_path.write_bytes(pub_pem)
            msg_path.write_bytes(data)
            sig_path.write_bytes(der_sig)
            proc = subprocess.run(
                [openssl, "dgst", "-sha256", "-verify", str(pub_path), "-signature", str(sig_path), str(msg_path)],
                capture_output=True,
            )
            return proc.returncode == 0


def format_detached_signature(raw_sig: bytes, key_id: str = DEFAULT_KEY_ID) -> str:
    if len(raw_sig) != 64:
        raise ValueError("Signature must be exactly 64 bytes")
    if not key_id or any(ch.isspace() for ch in key_id):
        raise ValueError(f"Invalid key_id: {key_id!r}")
    b64 = base64.b64encode(raw_sig).decode("ascii")
    return f"{SIG_FORMAT_HEADER}\nalg={SIG_ALGORITHM}\nkey={key_id}\nsig={b64}\n"


def parse_detached_signature(text: str) -> tuple[str, bytes]:
    """Parse a `dotisle-sig-v1` detached signature file and return (key_id, raw_sig_64)."""
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines or lines[0] != SIG_FORMAT_HEADER:
        raise ValueError("Missing dotisle-sig-v1 header")
    fields: dict[str, str] = {}
    for line in lines[1:]:
        if "=" not in line:
            raise ValueError(f"Invalid signature field: {line!r}")
        k, v = line.split("=", 1)
        fields[k.strip()] = v.strip()
    if fields.get("alg") != SIG_ALGORITHM:
        raise ValueError(f"Unsupported algorithm: {fields.get('alg')!r}")
    key_id = fields.get("key", "")
    sig_b64 = fields.get("sig", "")
    if not key_id or not sig_b64:
        raise ValueError("Missing key or sig field")
    raw_sig = base64.b64decode(sig_b64, validate=True)
    if len(raw_sig) != 64:
        raise ValueError(f"Expected 64-byte signature, got {len(raw_sig)} bytes")
    return key_id, raw_sig


def sign_manifest_bytes(manifest_bytes: bytes, priv_pem: bytes, key_id: str = DEFAULT_KEY_ID) -> str:
    raw_sig = sign_bytes_p1363(manifest_bytes, priv_pem)
    return format_detached_signature(raw_sig, key_id=key_id)


def verify_manifest_bytes(manifest_bytes: bytes, sig_text: str, pubkey_xy_hex: str) -> bool:
    try:
        _, raw_sig = parse_detached_signature(sig_text)
    except Exception:
        return False
    return verify_bytes_p1363(manifest_bytes, raw_sig, pubkey_xy_hex)


def _strip_cpp_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def _extract_balanced_braces(text: str, open_idx: int) -> tuple[str, int]:
    if open_idx < 0 or open_idx >= len(text) or text[open_idx] != "{":
        raise ValueError("Expected '{' when parsing kPinnedManifestKeys")
    depth = 0
    in_str = False
    escaped = False
    for idx in range(open_idx, len(text)):
        ch = text[idx]
        if in_str:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_str = False
            continue
        if ch == '"':
            in_str = True
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[open_idx + 1 : idx], idx + 1
    raise ValueError("Unterminated brace block while parsing kPinnedManifestKeys")


def parse_pinned_keys_from_header_text(header_text: str) -> list[tuple[str, str]]:
    """Parse active (non-zero) kPinnedManifestKeys entries from updater_security.h text."""
    cleaned = _strip_cpp_comments(header_text)
    decl_match = re.search(r"\bkPinnedManifestKeys\b", cleaned)
    if not decl_match:
        raise ValueError("kPinnedManifestKeys definition not found in header")
    outer_open = cleaned.find("{", decl_match.end())
    if outer_open == -1:
        raise ValueError("kPinnedManifestKeys initializer block not found")
    outer_body, _ = _extract_balanced_braces(cleaned, outer_open)
    inner_stripped = outer_body.strip()
    if inner_stripped.startswith("{") and inner_stripped.endswith("}"):
        entries_body, _ = _extract_balanced_braces(inner_stripped, 0)
    else:
        entries_body = outer_body

    active_keys: list[tuple[str, str]] = []
    pos = 0
    while pos < len(entries_body):
        entry_open = entries_body.find("{", pos)
        if entry_open == -1:
            break
        entry_body, pos = _extract_balanced_braces(entries_body, entry_open)
        key_id_match = re.search(r'"([^"]+)"', entry_body)
        if not key_id_match:
            raise ValueError(f"Malformed kPinnedManifestKeys entry (missing keyId): {entry_body.strip()!r}")
        key_id = key_id_match.group(1).strip()
        bytes_open = entry_body.find("{", key_id_match.end())
        if bytes_open == -1:
            raise ValueError(f"Malformed kPinnedManifestKeys entry for {key_id!r} (missing byte initializer)")
        bytes_body, _ = _extract_balanced_braces(entry_body, bytes_open)
        tokens = [tok.strip() for tok in bytes_body.split(",") if tok.strip()]
        if not tokens:
            continue
        parsed_bytes: list[int] = []
        for tok in tokens:
            try:
                val = int(tok, 0)
            except ValueError as exc:
                raise ValueError(f"Invalid byte literal {tok!r} in kPinnedManifestKeys[{key_id!r}]") from exc
            if not (0 <= val <= 0xFF):
                raise ValueError(f"Byte literal out of range ({val}) in kPinnedManifestKeys[{key_id!r}]")
            parsed_bytes.append(val)
        if all(b == 0 for b in parsed_bytes):
            continue
        if len(parsed_bytes) != 64:
            raise ValueError(
                f"Expected 64-byte P-256 public key in kPinnedManifestKeys[{key_id!r}], got {len(parsed_bytes)} bytes"
            )
        active_keys.append((key_id, bytes(parsed_bytes).hex()))

    if not active_keys:
        raise ValueError("No active pinned manifest public keys found in kPinnedManifestKeys")
    return active_keys


def load_pinned_keys_from_header(header_path: Path) -> list[tuple[str, str]]:
    """Read and parse active kPinnedManifestKeys entries from a C++ header file."""
    if not header_path.is_file():
        raise ValueError(f"Pinned key header not found: {header_path}")
    return parse_pinned_keys_from_header_text(header_path.read_text(encoding="utf-8"))


def verify_manifest_bytes_pinned(
    manifest_bytes: bytes,
    sig_text: str,
    pinned_keys: list[tuple[str, str]],
    *,
    reject_ephemeral: bool = True,
) -> tuple[bool, str, str]:
    """Verify a detached signature against active pinned keys (key_id first, then rollover fallback).

    Returns (ok, matched_key_id, error_message).
    """
    if not pinned_keys:
        return False, "", "No active pinned keys provided"
    try:
        sig_key_id, _ = parse_detached_signature(sig_text)
    except Exception as exc:
        return False, "", f"Invalid detached signature: {exc}"
    if reject_ephemeral and sig_key_id == EPHEMERAL_KEY_ID:
        return False, "", f"Ephemeral signature key ({EPHEMERAL_KEY_ID}) is not allowed"

    ordered = [item for item in pinned_keys if item[0] == sig_key_id] + [
        item for item in pinned_keys if item[0] != sig_key_id
    ]
    for pinned_key_id, pubkey_xy_hex in ordered:
        if verify_manifest_bytes(manifest_bytes, sig_text, pubkey_xy_hex):
            return True, pinned_key_id, ""
    pinned_ids = ", ".join(k for k, _ in pinned_keys)
    return (
        False,
        "",
        f"Signature (key={sig_key_id}) did not match any active pinned key [{pinned_ids}]",
    )


def _load_private_pem(key_file: Path | None, key_env: str | None) -> bytes:
    if key_file is not None:
        return key_file.read_bytes()
    if key_env:
        val = os.environ.get(key_env, "")
        if val.strip():
            return val.encode("utf-8")
    raise ValueError("Private key PEM must be supplied via --key-file or --key-env")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Sign and verify DotIsle OTA SHA-256 manifests.")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_keygen = sub.add_parser("keygen", help="Generate a new ECDSA P-256 keypair")
    p_keygen.add_argument("--private-out", type=Path, required=True)
    p_keygen.add_argument("--public-out", type=Path, required=True)

    p_pub = sub.add_parser("pubkey-hex", help="Print 128-char hex X||Y public key")
    p_pub.add_argument("--key-file", type=Path)
    p_pub.add_argument("--key-env", default=None)
    p_pub.add_argument("--public-file", type=Path)

    p_sign = sub.add_parser("sign", help="Sign a manifest file and write a detached .sig")
    p_sign.add_argument("--manifest", type=Path, required=True)
    p_sign.add_argument("--output", type=Path, required=True)
    p_sign.add_argument("--key-file", type=Path)
    p_sign.add_argument("--key-env", default=None)
    p_sign.add_argument("--key-id", default=DEFAULT_KEY_ID)

    p_verify = sub.add_parser("verify", help="Verify a detached .sig over a manifest file")
    p_verify.add_argument("--manifest", type=Path, required=True)
    p_verify.add_argument("--signature", type=Path, required=True)
    p_verify.add_argument("--pubkey-hex", default=None)
    p_verify.add_argument("--public-file", type=Path)
    p_verify.add_argument("--key-file", type=Path)
    p_verify.add_argument("--key-env", default=None)
    p_verify.add_argument("--pinned-header", type=Path, default=None)

    args = parser.parse_args(argv)
    if args.cmd == "keygen":
        priv_pem, pub_pem, xy_hex = generate_keypair_pem()
        args.private_out.parent.mkdir(parents=True, exist_ok=True)
        args.public_out.parent.mkdir(parents=True, exist_ok=True)
        args.private_out.write_bytes(priv_pem)
        args.public_out.write_bytes(pub_pem)
        print(xy_hex)
        return 0

    if args.cmd == "pubkey-hex":
        if args.public_file is not None:
            print(public_key_xy_hex_from_public_pem(args.public_file.read_bytes()))
        else:
            priv_pem = _load_private_pem(args.key_file, args.key_env)
            print(public_key_xy_hex_from_private_pem(priv_pem))
        return 0

    if args.cmd == "sign":
        priv_pem = _load_private_pem(args.key_file, args.key_env)
        sig_text = sign_manifest_bytes(args.manifest.read_bytes(), priv_pem, key_id=args.key_id)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(sig_text, encoding="ascii", newline="\n")
        return 0

    if args.cmd == "verify":
        if args.pinned_header is not None:
            try:
                pinned_keys = load_pinned_keys_from_header(args.pinned_header)
            except Exception as exc:
                print(f"Failed to load pinned keys: {exc}", file=sys.stderr)
                return 1
            ok, matched_key_id, err = verify_manifest_bytes_pinned(
                args.manifest.read_bytes(),
                args.signature.read_text(encoding="ascii"),
                pinned_keys,
                reject_ephemeral=True,
            )
            if not ok:
                print(f"Signature verification FAILED: {err}", file=sys.stderr)
                return 1
            print(f"Signature verification OK (pinned key: {matched_key_id})")
            return 0
        if args.pubkey_hex:
            xy_hex = args.pubkey_hex
        elif args.public_file is not None:
            xy_hex = public_key_xy_hex_from_public_pem(args.public_file.read_bytes())
        else:
            priv_pem = _load_private_pem(args.key_file, args.key_env)
            xy_hex = public_key_xy_hex_from_private_pem(priv_pem)
        ok = verify_manifest_bytes(
            args.manifest.read_bytes(),
            args.signature.read_text(encoding="ascii"),
            xy_hex,
        )
        if not ok:
            print("Signature verification FAILED", file=sys.stderr)
            return 1
        print("Signature verification OK")
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
