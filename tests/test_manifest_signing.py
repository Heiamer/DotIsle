import contextlib
import hashlib
import io
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "build"))
import publish_release_channels as channels
import sign_manifest as sm


class ManifestSigningTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.manifest_bytes = (
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  LyricIsland-5.6.3-Portable.zip\n"
        ).encode("ascii")

    def test_sign_and_verify_roundtrip_and_tamper_rejection(self):
        priv_pem, pub_pem, pub_hex = sm.generate_keypair_pem()
        self.assertEqual(len(pub_hex), 128)
        self.assertEqual(sm.public_key_xy_hex_from_private_pem(priv_pem), pub_hex)
        self.assertEqual(sm.public_key_xy_hex_from_public_pem(pub_pem), pub_hex)

        sig_text = sm.sign_manifest_bytes(self.manifest_bytes, priv_pem, key_id="dotisle-ota-2026-primary")
        key_id, raw_sig = sm.parse_detached_signature(sig_text)
        self.assertEqual(key_id, "dotisle-ota-2026-primary")
        self.assertEqual(len(raw_sig), 64)

        self.assertTrue(sm.verify_manifest_bytes(self.manifest_bytes, sig_text, pub_hex))
        self.assertFalse(sm.verify_manifest_bytes(self.manifest_bytes + b" ", sig_text, pub_hex))

        _, _, other_pub_hex = sm.generate_keypair_pem()
        self.assertFalse(sm.verify_manifest_bytes(self.manifest_bytes, sig_text, other_pub_hex))

        # Tamper one byte in signature
        bad_raw = bytes([raw_sig[0] ^ 0x01]) + raw_sig[1:]
        bad_sig = sm.format_detached_signature(bad_raw, key_id=key_id)
        self.assertFalse(sm.verify_manifest_bytes(self.manifest_bytes, bad_sig, pub_hex))

    def test_cli_keygen_sign_verify_and_key_env(self):
        priv_path = self.root / "priv.pem"
        pub_path = self.root / "pub.pem"
        manifest_path = self.root / "LyricIsland-5.6.3-SHA256.txt"
        sig_path = self.root / "LyricIsland-5.6.3-SHA256.txt.sig"
        manifest_path.write_bytes(self.manifest_bytes)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = sm.main(["keygen", "--private-out", str(priv_path), "--public-out", str(pub_path)])
        self.assertEqual(rc, 0)
        pub_hex = out.getvalue().strip()
        self.assertEqual(len(pub_hex), 128)

        env_name = "DOTISLE_TEST_SIGNING_KEY_PEM"
        os.environ[env_name] = priv_path.read_text(encoding="utf-8")
        self.addCleanup(os.environ.pop, env_name, None)

        self.assertEqual(
            sm.main(
                [
                    "sign",
                    "--manifest",
                    str(manifest_path),
                    "--output",
                    str(sig_path),
                    "--key-env",
                    env_name,
                    "--key-id",
                    "dotisle-ota-2026-next",
                ]
            ),
            0,
        )
        self.assertTrue(sig_path.is_file())
        self.assertEqual(
            sm.main(
                [
                    "verify",
                    "--manifest",
                    str(manifest_path),
                    "--signature",
                    str(sig_path),
                    "--pubkey-hex",
                    pub_hex,
                ]
            ),
            0,
        )

        # Tamper manifest and confirm verify fails with non-zero exit
        manifest_path.write_bytes(self.manifest_bytes.replace(b"5.6.3", b"5.6.4"))
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc_fail = sm.main(
                [
                    "verify",
                    "--manifest",
                    str(manifest_path),
                    "--signature",
                    str(sig_path),
                    "--public-file",
                    str(pub_path),
                ]
            )
        self.assertEqual(rc_fail, 1)

    def test_publish_release_channels_includes_detached_signature_when_present(self):
        version = "5.6.3"
        assets = self.root / "mirror-ota"
        assets.mkdir()
        archive = assets / f"LyricIsland-{version}-Portable.zip"
        archive.write_bytes(b"portable-zip")
        checksum = assets / f"LyricIsland-{version}-SHA256.txt"
        checksum.write_text(
            f"{hashlib.sha256(archive.read_bytes()).hexdigest()}  {archive.name}\n",
            encoding="ascii",
        )
        priv_pem, _, _ = sm.generate_keypair_pem()
        sig = assets / f"LyricIsland-{version}-SHA256.txt.sig"
        sig.write_text(sm.sign_manifest_bytes(checksum.read_bytes(), priv_pem), encoding="ascii")

        notes = self.root / f"DotIsle-{version}-Notes.md"
        notes.write_text("# Notes\n", encoding="utf-8")
        sources = self.root / "UpdateSources.json"
        sources.write_text(
            json.dumps(
                {
                    "giteeRepository": "https://gitee.com/heiamer/DotIsle",
                    "gitcodeRepository": "https://gitcode.com/Heiamer/DotIsle",
                }
            ),
            encoding="utf-8",
        )

        upload_assets = channels.mirror_upload_assets(archive, checksum)
        self.assertEqual([p.name for p in upload_assets], [archive.name, checksum.name, sig.name])

        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            rc = channels.main(
                [
                    "--version",
                    version,
                    "--assets-dir",
                    str(assets),
                    "--notes-file",
                    str(notes),
                    "--sources",
                    str(sources),
                    "--dry-run",
                ]
            )
        self.assertEqual(rc, 0)
        self.assertIn(sig.name, output.getvalue())

    def _format_cpp_bytes(self, xy_hex: str) -> str:
        raw = bytes.fromhex(xy_hex)
        return ", ".join(f"0x{b:02x}" for b in raw)

    def _write_pinned_header(self, entries: list[tuple[str, str | None]]) -> Path:
        parts = []
        for key_id, xy_hex in entries:
            if xy_hex is None:
                parts.append(f'    {{"{key_id}", {{}}}},')
            else:
                parts.append(f'    {{"{key_id}", {{{self._format_cpp_bytes(xy_hex)}}}}},')
        content = (
            "inline constexpr std::array<PinnedPublicKey, 2> kPinnedManifestKeys{{\n" + "\n".join(parts) + "\n}};\n"
        )
        header = self.root / "updater_security.h"
        header.write_text(content, encoding="utf-8")
        return header

    def test_load_pinned_keys_from_real_updater_security_header(self):
        real_header = Path(__file__).resolve().parents[1] / "Cpp" / "island-core" / "src" / "updater_security.h"
        pinned = sm.load_pinned_keys_from_header(real_header)
        self.assertEqual(len(pinned), 1)
        key_id, pub_hex = pinned[0]
        self.assertEqual(key_id, "dotisle-ota-2026-primary")
        self.assertEqual(len(pub_hex), 128)
        self.assertTrue(pub_hex.startswith("8021c00d05291734"))
        self.assertTrue(pub_hex.endswith("a8671e7e04"))

    def test_load_pinned_keys_rejects_empty_or_malformed_headers(self):
        empty_header = self._write_pinned_header([("dotisle-ota-2026-primary", None), ("dotisle-ota-2026-next", None)])
        with self.assertRaisesRegex(ValueError, "No active pinned"):
            sm.load_pinned_keys_from_header(empty_header)

        all_zero_header = self._write_pinned_header([("dotisle-ota-2026-primary", "00" * 64)])
        with self.assertRaisesRegex(ValueError, "No active pinned"):
            sm.load_pinned_keys_from_header(all_zero_header)

        short_header = self.root / "short.h"
        short_header.write_text(
            'inline constexpr std::array<PinnedPublicKey, 1> kPinnedManifestKeys{{{"k", {0x01, 0x02}}}};\n',
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "64-byte"):
            sm.load_pinned_keys_from_header(short_header)

        missing_decl = self.root / "missing.h"
        missing_decl.write_text("// no keys here\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "not found"):
            sm.load_pinned_keys_from_header(missing_decl)

    def test_verify_pinned_header_supports_rollover_and_rejects_ephemeral_and_wrong_key(self):
        priv1, _, pub1 = sm.generate_keypair_pem()
        priv2, _, pub2 = sm.generate_keypair_pem()
        other_priv, _, _ = sm.generate_keypair_pem()

        header = self._write_pinned_header(
            [
                ("dotisle-ota-2026-primary", pub1),
                ("dotisle-ota-2026-next", pub2),
            ]
        )
        manifest_path = self.root / "LyricIsland-5.6.3-SHA256.txt"
        sig_path = self.root / "LyricIsland-5.6.3-SHA256.txt.sig"
        manifest_path.write_bytes(self.manifest_bytes)

        # Direct match on primary key_id
        sig_path.write_text(
            sm.sign_manifest_bytes(self.manifest_bytes, priv1, key_id="dotisle-ota-2026-primary"),
            encoding="ascii",
        )
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = sm.main(
                [
                    "verify",
                    "--manifest",
                    str(manifest_path),
                    "--signature",
                    str(sig_path),
                    "--pinned-header",
                    str(header),
                ]
            )
        self.assertEqual(rc, 0)
        self.assertIn("dotisle-ota-2026-primary", out.getvalue())

        # Rollover fallback: signed with slot 2 key, even if key_id hint names slot 1
        sig_path.write_text(
            sm.sign_manifest_bytes(self.manifest_bytes, priv2, key_id="dotisle-ota-2026-primary"),
            encoding="ascii",
        )
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = sm.main(
                [
                    "verify",
                    "--manifest",
                    str(manifest_path),
                    "--signature",
                    str(sig_path),
                    "--pinned-header",
                    str(header),
                ]
            )
        self.assertEqual(rc, 0)
        self.assertIn("dotisle-ota-2026-next", out.getvalue())

        # Wrong key fails
        sig_path.write_text(
            sm.sign_manifest_bytes(self.manifest_bytes, other_priv, key_id="dotisle-ota-2026-primary"),
            encoding="ascii",
        )
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = sm.main(
                [
                    "verify",
                    "--manifest",
                    str(manifest_path),
                    "--signature",
                    str(sig_path),
                    "--pinned-header",
                    str(header),
                ]
            )
        self.assertEqual(rc, 1)
        self.assertIn("did not match", err.getvalue())

        # Ephemeral key is rejected even if its public key were somehow in the header
        sig_path.write_text(
            sm.sign_manifest_bytes(self.manifest_bytes, priv1, key_id=sm.EPHEMERAL_KEY_ID),
            encoding="ascii",
        )
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = sm.main(
                [
                    "verify",
                    "--manifest",
                    str(manifest_path),
                    "--signature",
                    str(sig_path),
                    "--pinned-header",
                    str(header),
                ]
            )
        self.assertEqual(rc, 1)
        self.assertIn(sm.EPHEMERAL_KEY_ID, err.getvalue())


if __name__ == "__main__":
    unittest.main()
