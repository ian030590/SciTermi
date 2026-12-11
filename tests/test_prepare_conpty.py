import base64
import hashlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from zipfile import ZipFile

WINDOWS = Path(__file__).resolve().parents[1] / "packaging" / "windows"
sys.path.insert(0, str(WINDOWS))
import prepare_conpty


def pe(machine):
    return b"MZ" + bytes(58) + (64).to_bytes(4, "little") + b"PE\0\0" + machine.to_bytes(2, "little")


def package(license_xml):
    content = io.BytesIO()
    with ZipFile(content, "w") as archive:
        manifest = ('<package xmlns="http://schemas.microsoft.com/packaging/2013/05/nuspec.xsd">'
                    f'<metadata>{license_xml}</metadata></package>')
        archive.writestr("Microsoft.Windows.Console.ConPTY.nuspec", manifest)
        for arch, machine in (("x86", 0x014C), ("x64", 0x8664), ("arm64", 0xAA64)):
            archive.writestr(f"runtimes/win-{arch}/native/conpty.dll", pe(machine))
            archive.writestr(f"build/native/runtimes/{arch}/OpenConsole.exe", pe(machine))
    data = content.getvalue()
    return data, base64.b64encode(hashlib.sha512(data).digest())


class ConptyStagingTests(unittest.TestCase):
    def test_stages_x64_and_repository_notice(self):
        data, digest = package('<license type="expression">MIT</license>')
        with tempfile.TemporaryDirectory() as temp:
            dest = Path(temp)
            prepare_conpty.stage(data, digest, dest)
            for name in ("conpty.dll", "OpenConsole.exe"):
                self.assertEqual((dest / name).read_bytes(), pe(0x8664))
            notice = dest / "licenses" / "ConPTY" / "ConPTY-LICENSE.txt"
            self.assertEqual(notice.read_bytes(), (WINDOWS / notice.name).read_bytes())

    def test_rejects_missing_or_different_expression(self):
        for declaration in ("", '<license type="file">MIT</license>', '<license>MIT</license>',
                            '<license type="expression">mit</license>',
                            '<license type="expression">MIT OR Apache-2.0</license>'):
            with self.subTest(declaration=declaration), tempfile.TemporaryDirectory() as temp:
                data, digest = package(declaration)
                dest = Path(temp)
                with self.assertRaisesRegex(ValueError, "MIT"):
                    prepare_conpty.stage(data, digest, dest)
                self.assertEqual(list(dest.iterdir()), [])

    def test_rejects_wrong_hash(self):
        data, _ = package('<license type="expression">MIT</license>')
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaisesRegex(ValueError, "SHA512"):
                prepare_conpty.stage(data, b"wrong", Path(temp))


if __name__ == "__main__":
    unittest.main()
