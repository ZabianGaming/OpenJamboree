# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.


"""The shader cache's integer-input analysis entries."""

import json
import os
import tempfile
import unittest

import nxs_cache as C


class AnalysisCacheTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.cache = C.Cache(temp.name)
        self.d1 = 'ab' + '0' * 62

    def test_round_trip_by_identity(self):
        self.assertIsNone(self.cache.analysis_get(self.d1, 'id1'))
        self.cache.analysis_put(self.d1, 'id1', {'3': 'uint'})
        self.assertEqual(self.cache.analysis_get(self.d1, 'id1'), {'3': 'uint'})
        self.assertIsNone(self.cache.analysis_get(self.d1, 'id2'))
        self.cache.analysis_put(self.d1, 'id1', {})
        self.assertEqual(self.cache.analysis_get(self.d1, 'id1'), {})

    def test_damaged_entries_are_misses(self):
        path = self.cache._p('xlate', self.d1, '.int-id1.json')
        os.makedirs(os.path.dirname(path))
        for text in ('{', '[1]', '{"3": 1}'):
            with self.subTest(text=text):
                with open(path, 'w', encoding='utf-8') as f:
                    f.write(text)
                self.assertIsNone(self.cache.analysis_get(self.d1, 'id1'))

    def test_gc_keeps_analysis_with_its_translation(self):
        kept, dropped = self.d1, 'cd' + '1' * 62
        for d1 in (kept, dropped):
            self.cache.xlate_put(d1, b'\x03\x02\x23\x07', {})
            self.cache.analysis_put(d1, 'id1', {})
        vk = os.path.join(self.cache.root, 'vk')
        os.makedirs(vk)
        with open(os.path.join(vk, 'k.json'), 'w', encoding='utf-8') as f:
            json.dump({'cache': {'d1': kept}}, f)
        self.cache.gc()
        self.assertEqual(self.cache.analysis_get(kept, 'id1'), {})
        self.assertIsNone(self.cache.analysis_get(dropped, 'id1'))


class PackTests(unittest.TestCase):
    SPV = bytes.fromhex('03022307') + bytes(28)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = temp.name
        self.vk = os.path.join(self.root, 'vk')

    def cache(self, chain='c1'):
        cache = C.Cache(self.root)
        self.addCleanup(cache.close)
        cache.set_chain(chain)
        return cache

    def publish(self, cache, number, chain='c1'):
        key = f'{number:016x}'
        cache.publish(key, self.SPV + number.to_bytes(8, 'little'), {'n': number, 'cache': {'chain': chain}})
        return key

    def test_loose_shaders_move_into_the_pack(self):
        cache = self.cache()
        keys = [self.publish(cache, n) for n in (0xfedcba9876543210, 7, 300)]
        before = {key: cache.lookup(key) for key in keys}
        self.assertEqual(cache.pack(), (3, 3))
        self.assertEqual(sorted(os.listdir(self.vk)), ['CHAIN', 'shaders.pack'])
        self.assertEqual({key: cache.lookup(key) for key in keys}, before)
        self.assertTrue(cache.published(keys[0], 'c1'))
        self.assertFalse(cache.published('0' * 16, 'c1'))

    def test_later_shaders_join_the_pack(self):
        cache = self.cache()
        first = self.publish(cache, 1)
        cache.pack()
        second = self.publish(cache, 2)
        self.assertEqual(cache.lookup(second)[1]['n'], 2)      # loose beside the pack
        self.assertEqual(cache.pack(), (2, 1))
        self.assertEqual(cache.pack(), (2, 0))
        self.assertEqual([cache.lookup(key)[1]['n'] for key in (first, second)], [1, 2])

    def test_another_chain_starts_a_new_pack(self):
        cache = self.cache()
        old = self.publish(cache, 1)
        cache.pack()
        cache.close()
        cache = self.cache('c2')
        self.assertIsNone(cache.lookup(old))
        self.assertFalse(cache.published(old, 'c2'))
        new = self.publish(cache, 2, 'c2')
        self.assertEqual(cache.pack(), (1, 1))
        self.assertIsNone(cache.lookup(old))
        self.assertEqual(cache.lookup(new)[1]['n'], 2)

    def test_batches_are_found_and_join_the_pack(self):
        cache = self.cache()
        loose = self.publish(cache, 1)
        setup = C.Cache(self.root, bundle=True)
        self.addCleanup(setup.close)
        batched = [self.publish(setup, n) for n in (2, 3)]
        setup.write_bundle('c1')
        setup.write_bundle('c1')                               # nothing new: no file
        self.assertEqual(sum(name.startswith('new-') for name in os.listdir(self.vk)), 1)
        resumed = C.Cache(self.root, bundle=True)
        self.addCleanup(resumed.close)
        self.assertTrue(all(resumed.published(key, 'c1') for key in [loose, *batched]))
        resumed.close()
        self.assertEqual(resumed.pack(), (3, 3))
        self.assertEqual(sorted(os.listdir(self.vk)), ['CHAIN', 'shaders.pack'])
        self.assertEqual([resumed.lookup(key)[1]['n'] for key in [loose, *batched]], [1, 2, 3])

    def test_unchanged_modules_are_reused_from_another_chain(self):
        setup = C.Cache(self.root, bundle=True)
        self.addCleanup(setup.close)
        setup.set_chain('c1')
        setup.publish('a' * 16, self.SPV, {'n': 1, 'cache': {'chain': 'c1', 'd2': 'same'}})
        setup.write_bundle('c1')
        setup.pack()
        setup.set_chain('c2')
        self.assertEqual(setup.final_get('same', 'a' * 16)[0], self.SPV)
        self.assertIsNone(setup.final_get('other', 'a' * 16))

    def test_damaged_packs_are_not_used(self):
        cache = self.cache()
        self.publish(cache, 1)
        cache.pack()
        path = os.path.join(self.vk, 'shaders.pack')
        with open(path, 'rb') as f: data = f.read()
        for bad in (b'', data[:40], b'X' + data[1:], data[:-5]):
            with self.subTest(size=len(bad)), tempfile.TemporaryDirectory() as temp:
                with open(os.path.join(temp, 'shaders.pack'), 'wb') as f: f.write(bad)
                self.assertIsNone(C.open_pack(temp))


if __name__ == '__main__':
    unittest.main()
