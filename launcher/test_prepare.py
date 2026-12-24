import contextlib
import io
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from launcher import prepare


class ShaderJobsTests(unittest.TestCase):
    def test_uses_half_the_processors_from_one_to_four(self):
        for cpus, jobs in ((None, 1), (1, 1), (2, 1), (4, 2), (6, 3), (8, 4), (24, 4)):
            with self.subTest(cpus=cpus):
                with patch.object(prepare.os, 'cpu_count', return_value=cpus):
                    self.assertEqual(prepare.shader_jobs(), jobs)

    def test_passes_the_job_count_to_archive_preparation(self):
        with tempfile.TemporaryDirectory() as temp:
            script = Path(temp) / 'tools' / 'nxshader' / 'nxs_archive.py'
            script.parent.mkdir(parents=True)
            script.touch()
            with patch.object(prepare, 'HERE', temp), patch.object(prepare, 'shader_jobs', return_value=3),                     patch.object(prepare, 'run') as run:
                prepare.prepare_vulkan_shaders('root', 'games', ('a.nx.bea', 'b.nx.bea'), (0, 1))
        args = run.call_args.args[0]
        self.assertEqual(args[args.index('--jobs') + 1], '3')
        self.assertEqual([args[i + 1] for i, item in enumerate(args) if item == '--archive'], ['a.nx.bea', 'b.nx.bea'])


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

    def prepare(self, action, version=None):
        with contextlib.redirect_stdout(io.StringIO()):
            with patch.object(prepare, 'release', return_value=version or self.version):
                with patch.object(prepare, 'prepare_vulkan_shaders', side_effect=action) as shaders:
                    prepare.prepare_vulkan_preview(str(self.data), str(self.game), self.build)
                    return shaders

    def build_shaders(self, root, games, archives, scale):
        self.assertEqual(Path(root), self.source)
        self.assertEqual(Path(games), self.game)
        self.assertEqual(len(archives), len(set(archives)))
        for profile in prepare.VULKAN_SHADER_PROFILES.values():
            self.assertTrue(set(profile).issubset(archives))
        self.assertIn('chara~pc01.nx.bea', archives)
        self.assertIn('object~obj19_goldblock.nx.bea', archives)
        self.assertNotIn('chara~pcMot_bd.nx.bea', archives)
        self.assertNotIn('bd~bd02.nx.bea', archives)
        self.archives = archives
        self.vk.mkdir(parents=True, exist_ok=True)
        (self.vk / 'CHAIN').write_text('current-chain\n', encoding='utf-8')

    def test_reuses_prepared_cache_until_version_or_chain_changes(self):
        self.prepare(self.build_shaders).assert_called_once()
        receipt = self.receipt.read_text().splitlines()
        self.assertEqual(receipt[:2], [self.version, 'current-chain'])
        self.assertRegex(receipt[2], r'^[0-9a-f]{16}$')
        self.prepare(self.build_shaders).assert_not_called()
        (self.source / 'romfs' / 'Archive' / 'chara~npc200.nx.bea').touch()
        self.prepare(self.build_shaders).assert_called_once()
        self.assertIn('chara~npc200.nx.bea', self.archives)
        self.receipt.write_text(f'{self.version}\ncurrent-chain\n', encoding='utf-8')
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

    def test_archive_sets_from_the_player_romfs(self):
        romfs = str(self.source / 'romfs')
        self.assertEqual(prepare.romfs_archives(romfs, prepare.MODEL_ARCHIVE),
                         ('chara~npc116.nx.bea', 'chara~pc01.nx.bea', 'object~obj19_goldblock.nx.bea'))
        self.assertEqual(prepare.romfs_archives(romfs, prepare.BACKGROUND_ARCHIVE),
                         ('bd~bd02.nx.bea', 'bd~bd05.nx.bea', 'mgm~mgm02.nx.bea', 'mg~mg1004.nx.bea'))
        self.assertEqual(prepare.romfs_archives(str(self.data / 'missing'), prepare.MODEL_ARCHIVE), ())

    def background(self, action):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            with patch.object(prepare, 'release', return_value=self.version):
                with patch.object(prepare, 'prepare_vulkan_shaders', side_effect=action) as shaders:
                    self.assertEqual(prepare.prepare_vulkan_background(str(self.data), str(self.game), self.build), 0)
        return shaders, out.getvalue()

    def test_background_waits_for_first_play_shaders(self):
        shaders, out = self.background(None)
        shaders.assert_not_called()
        self.assertIn('waits for the first-Play shaders', out)

    def test_background_prepares_what_first_play_left_once(self):
        self.prepare(self.build_shaders)
        calls = []
        shaders, _ = self.background(lambda root, games, archives, scale, jobs: calls.append((archives, scale, jobs)))
        shaders.assert_called_once()
        archives, scale, jobs = calls[0]
        self.assertEqual(archives, ('bd~bd02.nx.bea', 'mgm~mgm02.nx.bea', 'mg~mg1004.nx.bea'))   # bd05 came with first Play
        self.assertIsNone(scale)
        self.assertEqual(jobs, max(1, prepare.shader_jobs() // 2))
        self.assertTrue((self.vk / 'background-setup.txt').is_file())
        shaders, out = self.background(None)
        shaders.assert_not_called()
        self.assertIn('already prepared', out)

    def test_background_runs_once_at_a_time(self):
        self.prepare(self.build_shaders)
        held = prepare.hold_lock(str(self.vk / 'background.lock'))
        self.addCleanup(held.close)
        shaders, out = self.background(None)
        shaders.assert_not_called()
        self.assertIn('already running', out)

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


class VulkanPipelineSetupTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.game = Path(temp.name)
        self.history = self.game / (prepare.GAME + '_nvn') / 'vk' / 'pipelines-setup.tsv'
        self.profile = b'# OpenJamboree pipelines v1 10de-2805-006 256'
        self.first = b'C\t0000000000000001'
        self.second = b'C\t0000000000000002'
        self.third = b'C\t0000000000000003'

    def seed(self, name, *records, profile=None):
        path = self.game / name
        path.write_bytes(b'\r\n'.join([profile or self.profile, *records]) + b'\r\n')
        return path

    def test_merges_matching_histories_in_priority_order(self):
        first = self.seed('first.tsv', self.second, self.first)
        second = self.seed('second.tsv', self.first, self.third, self.second)
        with contextlib.redirect_stdout(io.StringIO()):
            prepare.install_pipeline_seed([first, second], self.game)
        self.assertEqual(self.history.read_bytes().splitlines(),
                         [self.profile, self.second, self.first, self.third])

    def test_failed_merge_preserves_installed_history(self):
        first = self.seed('first.tsv', self.first)
        different = self.seed('different.tsv', self.second,
                              profile=self.profile.replace(b'2805', b'2806'))
        malformed = self.seed('malformed.tsv', b'C\tbad-shader')
        with contextlib.redirect_stdout(io.StringIO()):
            prepare.install_pipeline_seed([first], self.game)
        for path, message in ((different, 'different renderer profiles'), (malformed, 'invalid pipeline')):
            with self.subTest(path=path), self.assertRaisesRegex(ValueError, message):
                prepare.install_pipeline_seed([first, path], self.game)
            self.assertEqual(self.history.read_bytes().splitlines(), [self.profile, self.first])

    def test_staging_does_not_compile_and_compile_reuses_installed_history(self):
        source = self.seed('first.tsv', self.first)
        with (contextlib.redirect_stdout(io.StringIO()),
              patch.object(prepare, 'run') as run,
              patch.object(prepare.subprocess, 'CREATE_NO_WINDOW', 0x08000000, create=True)):
            prepare.finish_pipeline_setup(self.game, [source], False)
            run.assert_not_called()
            prepare.finish_pipeline_setup(self.game, None, True)
        run.assert_called_once_with([str(self.game / (prepare.GAME + '.exe')),
                                     '--prepare-vulkan-pipeline-cache'],
                                    'Compiling Vulkan pipelines', creationflags=0x08000000)

    def test_compile_requires_a_local_history(self):
        with (contextlib.redirect_stdout(io.StringIO()) as output,
              patch.object(prepare, 'run') as run, self.assertRaises(SystemExit)):
            prepare.finish_pipeline_setup(self.game, None, True)
        run.assert_not_called()
        self.assertIn('Select a local history', output.getvalue())


if __name__ == '__main__':
    unittest.main()
