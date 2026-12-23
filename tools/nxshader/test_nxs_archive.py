# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.

"""Synthetic SCNE fixtures for standalone shader discovery."""

from compression import zstd
import struct
import unittest

import contextlib
import io

import nxs_archive
from nxs_archive import BNSH_MAGIC, archive_assets, plan_batches


def make_archive(tag, contents, *, compressed=False, declared_size=None):
    table = 0x58
    entry = table + 8
    offset = entry + 0x48
    data = bytearray(offset)
    data[:4] = b'SCNE'
    data[0xc:0xe] = b'\xff\xfe'
    struct.pack_into('<I', data, 0x20, 1)
    struct.pack_into('<Q', data, 0x30, table)
    struct.pack_into('<Q', data, table, entry)
    data[entry:entry + 4] = b'ASST'
    data[entry + 0x1c:entry + 0x1c + len(tag)] = tag
    payload = zstd.compress(contents) if compressed else contents
    size = len(contents) if declared_size is None else declared_size
    struct.pack_into('<II', data, entry + 0x14, len(payload), size)
    struct.pack_into('<Q', data, entry + 0x38, offset)
    return bytes(data) + payload


class ArchiveAssetsTests(unittest.TestCase):
    def test_untagged_bnsh_is_available_only_to_shader_discovery(self):
        contents = BNSH_MAGIC + b'synthetic standalone data'
        for compressed in (False, True):
            with self.subTest(compressed=compressed):
                archive = make_archive(b'', contents, compressed=compressed)
                self.assertEqual(list(archive_assets(archive, include_untagged_shaders=True)), [contents])
                self.assertEqual(list(archive_assets(archive, {b'_LYTTEX'})), [])

    def test_untagged_non_shader_is_ignored(self):
        archive = make_archive(b'', b'synthetic non-shader data' * 512, compressed=True)
        self.assertEqual(list(archive_assets(archive, include_untagged_shaders=True)), [])

    def test_untagged_shader_length_is_checked(self):
        contents = BNSH_MAGIC + b'synthetic standalone data'
        archive = make_archive(b'', contents, compressed=True, declared_size=len(contents) - 1)
        with self.assertRaises(ValueError):
            list(archive_assets(archive, include_untagged_shaders=True))

    def test_tagged_asset_can_wrap_shaders(self):
        contents = b'wrapper' + BNSH_MAGIC + b'synthetic shader data'
        archive = make_archive(b'_SHARCPK', contents, compressed=True)
        self.assertEqual(list(archive_assets(archive, include_untagged_shaders=True)), [contents])



class PlanBatchesTests(unittest.TestCase):
    def plan(self, archives, published=()):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            result = plan_batches(archives, lambda key: key in published)
        return result + (out.getvalue().splitlines(),)

    def test_each_missing_key_once_from_its_first_archive(self):
        records, batches, lines = self.plan([('a', {'k2': b'a2', 'k1': b'a1'}), ('b', {'k1': b'b1', 'k3': b'b3', 'k0': b'b0'})],
                                            published={'k0'})
        self.assertEqual(records, {'k1': b'a1', 'k2': b'a2', 'k3': b'b3'})
        self.assertEqual(batches, [['k1', 'k2'], ['k3']])
        self.assertEqual(lines, ['a: 2 shader keys, 0 reused', 'b: 3 shader keys, 2 reused'])

    def test_batches_do_not_cross_archives(self):
        first = {f'a{i:03d}': b'' for i in range(nxs_archive.BATCH + 1)}
        _, batches, _ = self.plan([('a', first), ('b', {'b000': b''})])
        self.assertEqual([len(batch) for batch in batches], [nxs_archive.BATCH, 1, 1])

    def test_archive_without_shaders_fails(self):
        with self.assertRaisesRegex(ValueError, 'empty.nx.bea'):
            self.plan([('empty.nx.bea', {})])


if __name__ == '__main__':
    unittest.main()
