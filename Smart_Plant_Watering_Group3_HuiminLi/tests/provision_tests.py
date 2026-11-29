"""Exercise actual provisioning generation in an isolated temporary folder."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

script=Path(__file__).resolve().parents[1]/'tools/provision.py'
spec=importlib.util.spec_from_file_location('plant_provision',script)
provision=importlib.util.module_from_spec(spec)
spec.loader.exec_module(provision)

class ProvisionTests(unittest.TestCase):
    def setUp(self):
        testRoot=script.parents[1]/'work/provision-tests'
        testRoot.mkdir(parents=True,exist_ok=True)
        self.directory=tempfile.TemporaryDirectory(dir=testRoot)
        assert Path(self.directory.name).resolve().is_relative_to(testRoot.resolve())
        self.addCleanup(self.directory.cleanup)
        self.destination=Path(self.directory.name)/'PlantSecretsLocal.h'
        self.parent=self.destination.parent/'PlantSecrets.h'
        self.parent.write_text('// tracked dependency\n')
        os.utime(self.parent,(946684800,946684800))
        self.override=patch.object(provision,'DEST',self.destination)
        self.override.start();self.addCleanup(self.override.stop)

    def generate(self,*extra,hub='02:00:00:00:00:01',node='02:00:00:00:00:02'):
        args=['provision.py','--hub-mac',hub,'--node-mac',node,*extra]
        with patch.object(sys,'argv',args),contextlib.redirect_stdout(io.StringIO()),contextlib.redirect_stderr(io.StringIO()):
            provision.main()

    def test_first_provision_invalidates_arduino_parent_dependency(self):
        self.generate()
        self.assertTrue(self.destination.exists())
        self.assertGreater(self.parent.stat().st_mtime,946684800)

    def test_generated_file_has_enabled_identity_and_random_keys(self):
        self.generate();text=self.destination.read_text()
        self.assertIn('PROVISIONED=true',text)
        for name in ['PMK','LMK']:
            line=next(line for line in text.splitlines() if name+'[16]' in line)
            self.assertEqual(line.count('0x'),16)
            self.assertNotIn('{'+','.join(['0x00']*16)+'}',line)
        self.assertIn('HUB_MAC[6]',text);self.assertIn('NODE_MAC[6]',text)

    def test_existing_keys_are_preserved_without_replace(self):
        self.generate();original=self.destination.read_bytes()
        with self.assertRaises(SystemExit):self.generate()
        self.assertEqual(self.destination.read_bytes(),original)

    def test_explicit_rotation_replaces_keys(self):
        self.generate();original=self.destination.read_bytes()
        self.generate('--replace')
        self.assertNotEqual(self.destination.read_bytes(),original)

    def test_invalid_and_identical_macs_are_rejected(self):
        for bad in ['00:00:00:00:00:00','03:00:00:00:00:01','not-a-mac']:
            with self.assertRaises(SystemExit):self.generate(hub=bad)
        with self.assertRaises(SystemExit):self.generate(node='02:00:00:00:00:01')
        self.assertFalse(self.destination.exists())

if __name__=='__main__':unittest.main(verbosity=2)
