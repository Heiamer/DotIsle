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


if __name__ == "__main__":
    unittest.main()
