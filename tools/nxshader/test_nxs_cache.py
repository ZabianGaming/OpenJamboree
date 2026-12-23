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


if __name__ == '__main__':
    unittest.main()
