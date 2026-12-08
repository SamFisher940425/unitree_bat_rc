"""Offline flashing-tool checks. The only transport is a generated fake executable."""
# SPDX-License-Identifier: GPL-3.0-only
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
VERSION = '0.2.6-dev'


class FlashBaselineTests(unittest.TestCase):
    def setUp(self):
        (ROOT / 'tmp').mkdir(exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(prefix='flash-test-', dir=ROOT / 'tmp')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        (self.root / 'tools').mkdir()
        self.script = self.root / 'tools/flash_baseline_wsl.sh'
        shutil.copy2(ROOT / 'tools/flash_baseline_wsl.sh', self.script)
        self.package = self.root / 'output/firmware' / VERSION
        self.package.mkdir(parents=True)
        self.contents = {}
        artifacts = []
        names = [('bootloader.bin', '0x0'), ('partition-table.bin', '0x8000'),
                 ('ota_data_initial.bin', '0xd000'), (f'unitree_bat_rc-{VERSION}.bin', '0x10000')]
        for name, offset in names:
            data = bytearray(288)
            data[0], data[12], data[23] = 0xe9, 5, 1
            data[48:57] = VERSION.encode('ascii')
            self.contents[name] = bytes(data)
            (self.package / name).write_bytes(data)
            artifacts.append({'file': name, 'initial_blank_board_offset': offset,
                              'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()})
        self.manifest = self.root / 'firmware/releases' / VERSION / 'manifest.json'
        self.manifest.parent.mkdir(parents=True)
        self.manifest.write_text(json.dumps({'firmware_version': VERSION, 'target': 'esp32c3', 'artifacts': artifacts}))
        self.log = self.root / 'calls.jsonl'
        fake = self.root / 'fake_python.exe'
        fake.write_text("""#!/usr/bin/env python3
import json, os, sys
with open(os.environ['BAT_RC_TEST_LOG'], 'a') as stream:
    stream.write(json.dumps(sys.argv[1:]) + '\\n')
if sys.argv[1:] == ['-m', 'esptool', 'version']:
    print('esptool.py v' + os.environ.get('BAT_RC_TEST_VERSION', '4.14.0'))
    print(os.environ.get('BAT_RC_TEST_VERSION', '4.14.0'))
elif sys.argv[1:] == ['-m', 'serial.tools.list_ports', '-v']:
    print('COM77 MOCK ONLY')
else:
    print('MOCK ONLY: no hardware transport')
""")
        fake.chmod(0o755)
        binary_dir = self.root / 'bin'
        binary_dir.mkdir()
        converter = binary_dir / 'wslpath'
        converter.write_text('#!/bin/sh\nprintf "%s\\n" "MOCK-WINDOWS:$2"\n')
        converter.chmod(0o755)
        self.env = dict(os.environ, BAT_RC_WINDOWS_PYTHON=str(fake), BAT_RC_TEST_LOG=str(self.log),
                        PATH=str(binary_dir) + os.pathsep + os.environ['PATH'])

    def run_tool(self, *arguments):
        self.log.write_text('')
        result = subprocess.run(['bash', str(self.script), *arguments], env=self.env,
                                text=True, capture_output=True)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()]
        return result, calls

    def test_help_and_invalid_arguments_do_not_open_transport(self):
        result, calls = self.run_tool('--help')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(calls, [])
        for arguments in [('COM0',), ('/dev/ttyUSB0',), ('COM77', '--erase-all')]:
            with self.subTest(arguments=arguments):
                result, calls = self.run_tool(*arguments)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(calls, [])

    def test_dry_run_never_sends_a_write(self):
        result, calls = self.run_tool('COM77', '--dry-run')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, [['-m', 'esptool', 'version']])
        self.assertIn('DRY RUN', result.stdout)

    def test_fake_backend_receives_the_initial_layout_only(self):
        result, calls = self.run_tool('COM77')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(calls), 2)
        command = calls[-1]
        self.assertEqual(command[command.index('--port') + 1], 'COM77')
        self.assertEqual(command[command.index('--before') + 1], 'no_reset')
        self.assertEqual(command[command.index('--after') + 1], 'no_reset')
        self.assertNotIn('--erase-all', command)
        self.assertNotIn('erase_flash', command)
        for offset in ['0x0', '0x8000', '0xd000', '0x10000']:
            self.assertIn(offset, command)
        self.assertTrue(command[-1].endswith(f'unitree_bat_rc-{VERSION}.bin'))

    def test_listing_is_metadata_only(self):
        result, calls = self.run_tool('--list-ports')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(calls, [['-m', 'serial.tools.list_ports', '-v']])

    def test_bad_or_missing_image_blocks_transport(self):
        name = 'bootloader.bin'
        (self.package / name).write_bytes(self.contents[name] + b'bad')
        result, calls = self.run_tool('COM77')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, [])
        (self.package / name).unlink()
        result, calls = self.run_tool('COM77')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, [])

    def test_tool_version_mismatch_blocks_writing(self):
        self.env['BAT_RC_TEST_VERSION'] = '5.0.0'
        result, calls = self.run_tool('COM77')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, [['-m', 'esptool', 'version']])

    def test_old_application_version_blocks_transport_even_with_matching_hash(self):
        name = f'unitree_bat_rc-{VERSION}.bin'
        old = bytearray(self.contents[name])
        old[48:57] = b'0.2.5-dev'
        (self.package / name).write_bytes(old)
        manifest = json.loads(self.manifest.read_text())
        for artifact in manifest['artifacts']:
            if artifact['file'] == name:
                artifact['sha256'] = hashlib.sha256(old).hexdigest()
        self.manifest.write_text(json.dumps(manifest))
        result, calls = self.run_tool('COM77')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, [])


if __name__ == '__main__':
    unittest.main()
