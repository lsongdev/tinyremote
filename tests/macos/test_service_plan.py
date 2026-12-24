"""Generate launchd plists only. Never installs or invokes launchctl/sudo."""
import pathlib
import plistlib
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = ROOT / 'macos/service.sh'


class ServicePlanTests(unittest.TestCase):
    def plan(self, *args):
        result = subprocess.run([str(SCRIPT), 'plan', *args], capture_output=True, check=True)
        return [plistlib.loads(part.lstrip() + b'</plist>')
                for part in result.stdout.split(b'</plist>') if part.strip()]

    def test_normal_host_default_is_loopback_and_user_only(self):
        host, helper = self.plan()
        self.assertEqual(host['Label'], 'org.lsong.tinyremote.host')
        self.assertEqual(host['LimitLoadToSessionType'], 'Aqua')
        self.assertNotIn('UserName', host)
        args = host['ProgramArguments']
        self.assertEqual(args, [
            '/Library/Application Support/TinyRemote/tinyremoted',
            'serve', '--listen', '127.0.0.1', '--port', '7444',
            '--token-file', str(pathlib.Path.home() / 'Library/Application Support/TinyRemote/token'),
            '--no-permission-prompt',
        ])
        self.assertTrue(host['RunAtLoad'])
        self.assertEqual(helper['ProgramArguments'][-1], 'input')

    def test_input_and_host_are_separate_jobs_using_same_binary(self):
        token_path = '/tmp/token with spaces & special chars'
        host, helper = self.plan('--listen', '192.168.2.111', '--port', '7445',
                                 '--token-file', token_path)
        self.assertEqual(helper['Label'], 'org.lsong.tinyremote.input')
        self.assertEqual(helper['UserName'], 'root')
        self.assertEqual(helper['ProgramArguments'], [host['ProgramArguments'][0], 'input'])
        self.assertTrue(helper['ProgramArguments'][0].startswith('/Library/Application Support/'))
        self.assertEqual(host['ProgramArguments'], [
            '/Library/Application Support/TinyRemote/tinyremoted',
            'serve', '--listen', '192.168.2.111', '--port', '7445',
            '--token-file', token_path, '--no-permission-prompt',
        ])
        self.assertNotIn(token_path, helper['ProgramArguments'])
        self.assertNotIn('LimitLoadToSessionType', helper)
        self.assertNotIn('--listen', helper['ProgramArguments'])

    def test_invalid_token_is_rejected_before_installing(self):
        with tempfile.TemporaryDirectory() as directory:
            token_path = pathlib.Path(directory) / 'token'
            for token in ['short', 'abcd efgh', 'a' * 257]:
                with self.subTest(length=len(token)):
                    token_path.write_text(token + '\n')
                    token_path.chmod(0o600)
                    result = subprocess.run([str(SCRIPT), 'install', '--token-file', str(token_path),
                                             '--binary', '/nonexistent'], capture_output=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(b'printable ASCII characters', result.stderr)

    def test_punctuation_token_passes_preflight(self):
        with tempfile.TemporaryDirectory() as directory:
            token_path = pathlib.Path(directory) / 'token'
            for token in ['test@.!+', 'A' * 256]:
                with self.subTest(length=len(token)):
                    token_path.write_text(token + '\n')
                    token_path.chmod(0o600)
                    result = subprocess.run([str(SCRIPT), 'install', '--token-file', str(token_path),
                                             '--binary', '/nonexistent'], capture_output=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(b'build the binary first', result.stderr)

    def test_invalid_settings_are_rejected(self):
        for args in [('--listen', '0.0.0.0'), ('--listen', '8.8.8.8'),
                     ('--listen', '127.0.0.1.'), ('--port', '0'), ('--port', '65536')]:
            with self.subTest(args=args):
                r = subprocess.run([str(SCRIPT), 'plan', *args], capture_output=True)
                self.assertNotEqual(r.returncode, 0)


if __name__ == '__main__':
    unittest.main()
