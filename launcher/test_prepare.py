import contextlib
import io
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from launcher import prepare


class ShaderJobsTests(unittest.TestCase):
    def test_follows_the_processors_and_the_memory(self):
        for cpus, ram, jobs in ((None, 32, 1), (2, 32, 1), (8, 32, 4), (24, 32, 12), (64, 64, 12), (16, 8, 4), (12, 16, 6), (8, 1, 1)):
            with self.subTest(cpus=cpus, ram=ram), patch.object(prepare.os, 'cpu_count', return_value=cpus):
                self.assertEqual(prepare.shader_jobs(ram=ram), jobs)

    def test_whole_game_names_the_executable(self):
        with tempfile.TemporaryDirectory() as temp:
            script = Path(temp) / 'tools' / 'nxshader' / 'nxs_archive.py'
            script.parent.mkdir(parents=True)
            script.touch()
            with (patch.object(prepare, 'HERE', temp), patch.object(prepare, 'shader_jobs', return_value=3),
                  patch.object(prepare, 'run') as run):
                prepare.prepare_vulkan_shaders('root', 'games', (0, 1))
        args = run.call_args.args[0]
        self.assertIn('--all', args)
        self.assertEqual(args[args.index('--jobs') + 1], '3')
        self.assertEqual(Path(args[args.index('--executable') + 1]), Path('root/exefs/main'))


class VulkanPreviewSetupTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.data = Path(temp.name)
        self.game = self.data / 'game'
        self.receipt = self.game / prepare.VULKAN_PREVIEW_RECEIPT
        self.vk = self.receipt.parent
        self.source = self.data / 'external-copy'
        (self.source / 'exefs').mkdir(parents=True)
        (self.source / 'exefs' / 'main').touch()
        archive = self.source / 'romfs' / 'Archive'
        archive.mkdir(parents=True)
        for name in ('chara~pc01.nx.bea', 'chara~npc116.nx.bea', 'chara~pcMot_bd.nx.bea', 'bd~bd02.nx.bea',
                     'bd~bd05.nx.bea', 'object~obj19_goldblock.nx.bea', 'mg~mg1004.nx.bea', 'mgm~mgm02.nx.bea'):
            (archive / name).touch()
        self.build = {'source': {'folder': str(self.source)}}
        self.version = '1.0.7-preview.21'
        need = patch.object(prepare, 'missing_vulkan_need', return_value=None)
        self.need = need.start()
        self.addCleanup(need.stop)

    def test_a_missing_runtime_is_named_before_any_work(self):
        self.need.return_value = 'Vulkan needs the .NET 10 Runtime'
        with patch.object(prepare, 'start_vulkan_textures') as textures, self.assertRaises(SystemExit):
            self.prepare(self.build_shaders)
        textures.assert_not_called()
        self.assertFalse(self.receipt.exists())
        self.need.return_value = None
        self.prepare(self.build_shaders).assert_called_once()
        self.need.return_value = 'only checked when shaders are made'
        self.prepare(self.build_shaders).assert_not_called()

    def prepare(self, action, version=None):
        with contextlib.redirect_stdout(io.StringIO()):
            with patch.object(prepare, 'release', return_value=version or self.version):
                with patch.object(prepare, 'prepare_vulkan_shaders', side_effect=action) as shaders:
                    prepare.prepare_vulkan_preview(str(self.data), str(self.game), self.build)
                    return shaders

    def build_shaders(self, root, games, scale):
        self.assertEqual(Path(root), self.source)
        self.assertEqual(Path(games), self.game)
        self.vk.mkdir(parents=True, exist_ok=True)
        (self.vk / 'CHAIN').write_text('current-chain\n', encoding='utf-8')

    def test_reuses_prepared_cache_until_version_or_chain_changes(self):
        self.prepare(self.build_shaders).assert_called_once()
        self.assertEqual(self.receipt.read_text().splitlines(), [self.version, 'current-chain', 'all'])
        self.prepare(self.build_shaders).assert_not_called()
        self.receipt.write_text(f'{self.version}\ncurrent-chain\n0123456789abcdef\n', encoding='utf-8')   # an older release prepared a part
        self.prepare(self.build_shaders).assert_called_once()
        updated = '1.0.7-preview.22'
        self.prepare(self.build_shaders, version=updated).assert_called_once()
        (self.vk / 'CHAIN').write_text('different-chain\n', encoding='utf-8')
        self.prepare(self.build_shaders, version=updated).assert_called_once()
        (self.vk / 'CHAIN').unlink()
        self.prepare(self.build_shaders, version=updated).assert_called_once()

    def test_failed_translation_does_not_mark_cache_ready(self):
        def fail_after_writing_chain(*args):
            self.build_shaders(*args)
            raise SystemExit(1)

        with self.assertRaises(SystemExit):
            self.prepare(fail_after_writing_chain)
        self.assertFalse(self.receipt.exists())
        self.prepare(self.build_shaders).assert_called_once()

    def test_texture_archives_from_the_player_romfs(self):
        found = prepare.texture_archives(str(self.source))
        self.assertEqual(found[len(prepare.SHARED_ARCHIVES):],
                         ('bd~bd02.nx.bea', 'bd~bd05.nx.bea', 'chara~npc116.nx.bea', 'chara~pc01.nx.bea', 'mgm~mgm02.nx.bea',
                          'mg~mg1004.nx.bea', 'object~obj19_goldblock.nx.bea'))
        self.assertEqual(prepare.romfs_archives(str(self.data / 'missing'), prepare.TEXTURE_ARCHIVE), ())

    def test_reset_retranslates_shaders_the_game_made(self):
        script = self.data / 'tools' / 'nxshader' / 'nxs_live.py'
        script.parent.mkdir(parents=True)
        script.touch()
        dumps = self.vk.parent / 'dumps'
        with patch.object(prepare, 'HERE', str(self.data)), patch.object(prepare.subprocess, 'run') as run:
            self.prepare(self.build_shaders)
            run.assert_not_called()                      # a fresh install has no game-made shaders yet
            dumps.mkdir(parents=True)
            (dumps / '0123456789abcdef.ctl').touch()
            (dumps / '0123456789abcdef.code').touch()
            self.receipt.unlink()                        # a published-cache reset
            run.return_value.stdout, run.return_value.returncode = 'prewarm: 1 shader dumps, 0 reused, 1 translated, 0 failed\n', 0
            self.prepare(self.build_shaders)
        args = run.call_args.args[0]
        self.assertEqual(args[args.index('--dump') + 1], str(dumps))
        self.assertIn('--prewarm', args)
        self.assertTrue(self.receipt.is_file())

    def test_failed_game_made_shaders_do_not_stop_play(self):
        script = self.data / 'tools' / 'nxshader' / 'nxs_live.py'
        script.parent.mkdir(parents=True)
        script.touch()
        dumps = self.vk.parent / 'dumps'
        dumps.mkdir(parents=True)
        (dumps / '0123456789abcdef.ctl').touch()
        with patch.object(prepare, 'HERE', str(self.data)), patch.object(prepare.subprocess, 'run') as run:
            run.return_value.stdout, run.return_value.returncode = '', 1
            self.prepare(self.build_shaders)
        self.assertTrue(self.receipt.is_file())

    def texture_tool(self):
        script = self.data / 'tools' / 'nxshader' / 'nxs_texture_cache.py'
        script.parent.mkdir(parents=True, exist_ok=True)
        script.touch()

    def test_textures_for_boards_and_minigames_prepared_once(self):
        self.texture_tool()
        texture_receipt = self.game / prepare.VULKAN_TEXTURE_RECEIPT
        with patch.object(prepare, 'HERE', str(self.data)), patch.object(prepare.subprocess, 'Popen') as popen:
            popen.return_value.wait.return_value = 0
            self.prepare(self.build_shaders)
            args = popen.call_args.args[0]
            archives = [args[i + 1] for i, a in enumerate(args) if a == '--archive']
            for name in ('chara~pc01.nx.bea', 'bd~bd02.nx.bea', 'bd~bd05.nx.bea', 'mg~mg1004.nx.bea', 'mgm~mgm02.nx.bea'):
                self.assertIn(name, archives)
            self.assertEqual(Path(args[args.index('--cache') + 1]), texture_receipt.parent)
            self.assertTrue(texture_receipt.is_file())
            popen.reset_mock()
            self.prepare(self.build_shaders).assert_not_called()
            popen.assert_not_called()                      # both receipts current: nothing runs
            texture_receipt.unlink()                       # an install whose shaders were prepared before this step
            self.prepare(self.build_shaders).assert_not_called()
            popen.assert_called_once()
            self.assertTrue(texture_receipt.is_file())

    def test_failed_textures_do_not_stop_play(self):
        self.texture_tool()
        with patch.object(prepare, 'HERE', str(self.data)), patch.object(prepare.subprocess, 'Popen') as popen:
            popen.return_value.wait.return_value = 1
            self.prepare(self.build_shaders)
        self.assertTrue(self.receipt.is_file())
        self.assertFalse((self.game / prepare.VULKAN_TEXTURE_RECEIPT).exists())

    def test_missing_game_copy_fails_without_translating(self):
        shutil.rmtree(self.source / 'romfs')
        with patch.object(prepare, 'prepare_vulkan_shaders') as shaders:
            with contextlib.redirect_stdout(io.StringIO()) as output, self.assertRaises(SystemExit):
                prepare.prepare_vulkan_preview(str(self.data), str(self.game), self.build)
        shaders.assert_not_called()
        self.assertIn('Game files are missing', output.getvalue())


class VulkanNeedTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dotnet = Path(temp.name) / 'dotnet' / ('dotnet.exe' if prepare.WIN else 'dotnet')
        self.dotnet.parent.mkdir()

    def need(self, works):
        env = {'ProgramFiles': str(self.dotnet.parent.parent), 'PATH': 'before'}
        with patch.dict(prepare.os.environ, env, clear=True), patch.object(prepare.shutil, 'which', return_value=None),                 patch.object(prepare, 'works', side_effect=works):
            return prepare.missing_vulkan_need(), prepare.os.environ['PATH']

    def test_no_runtime_or_one_too_old(self):
        self.assertIn('.NET 10', self.need(lambda args: True)[0])
        self.dotnet.touch()
        self.assertIn('.NET 10', self.need(lambda args: False)[0])

    def test_a_runtime_outside_the_path_is_used(self):
        self.dotnet.touch()
        need, path = self.need(lambda args: True)
        self.assertIsNone(need)
        self.assertEqual(path, str(self.dotnet.parent) + prepare.os.pathsep + 'before')


class VulkanPartsTests(unittest.TestCase):
    """The driver's part of setup: what each exit code leads to, and when it runs again"""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.games = Path(temp.name)
        self.pairs = self.games / prepare.VULKAN_PAIRS
        self.receipt = self.games / prepare.VULKAN_PARTS_RECEIPT
        self.pairs.parent.mkdir(parents=True)
        self.pairs.write_bytes(b'programs')
        self.parts = [self.pairs.parent / ('parts-10de-2805' + end) for end in ('.bin', '.idx')]

    def prepare(self, *codes, device='gpu-1', release='1.0', chain='chain-1'):
        """→ (runs started, printed text)"""
        def process(*args, **kwargs):
            result = Mock(stdout=io.StringIO('[vk] noise\nprogress 0.500 Preparing\npipeline parts: done\n'))
            result.wait.return_value = codes[popen.call_count - 1]
            return result
        with (patch.object(prepare, 'vulkan_device', return_value=device), patch.object(prepare, 'release', return_value=release),
              patch.object(prepare, 'log_line'), patch.object(prepare.subprocess, 'Popen', side_effect=process) as popen,
              contextlib.redirect_stdout(io.StringIO()) as out):
            prepare.prepare_vulkan_parts(str(self.games), chain, (0.8, 1.0))
        return popen.call_count, out.getvalue()

    def test_runs_once_for_a_release_device_and_program_list(self):
        runs, out = self.prepare(0)
        self.assertEqual(runs, 1)
        self.assertIn('progress 0.900 Preparing', out)
        self.assertNotIn('noise', out)
        self.assertEqual(self.receipt.read_text().splitlines()[4], 'ready')
        self.assertEqual(self.prepare()[0], 0)
        self.assertEqual(self.prepare(0, device='gpu-2')[0], 1)
        self.assertEqual(self.prepare(0, device='gpu-2', release='1.1')[0], 1)

    def test_parts_of_other_shaders_are_removed(self):
        self.prepare(0)
        for part in self.parts: part.touch()
        self.prepare(0, release='1.1')
        self.assertTrue(all(part.exists() for part in self.parts))          # the same shaders: only what is missing is built
        self.prepare(0, chain='chain-2')
        self.assertFalse(any(part.exists() for part in self.parts))

    def test_a_crash_or_hang_is_tried_again_and_never_fatal(self):
        self.assertEqual(self.prepare(0xC0000005, 3, 0)[0], 3)
        self.assertEqual(self.receipt.read_text().splitlines()[4], 'ready')
        self.receipt.unlink()
        self.assertEqual(self.prepare(3, 3, 3, 3)[0], 4)
        self.assertEqual(self.receipt.read_text().splitlines()[4], 'failed')
        self.assertEqual(self.prepare()[0], 0)        # not at every Play

    def test_low_memory_and_unsupported_devices_are_not_repeated(self):
        for code, result in ((2, 'partial'), (1, 'unsupported')):
            with self.subTest(result):
                self.receipt.unlink(missing_ok=True)
                self.assertEqual(self.prepare(code)[0], 1)
                self.assertEqual(self.receipt.read_text().splitlines()[4], result)

    def test_without_a_device_nothing_is_recorded(self):
        self.assertEqual(self.prepare(device=None)[0], 0)
        self.assertFalse(self.receipt.exists())


if __name__ == '__main__':
    unittest.main()
