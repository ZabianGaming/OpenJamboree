# OpenJamboree - see LICENSE.txt and NOTICE.txt.
"""Synthetic programs, lists and histories for the pipeline pair list."""

import contextlib
import hashlib
import io
from pathlib import Path
import struct
import tempfile
import unittest

import nxs_pairs as P
from nxs_archive import BNSH_MAGIC, CONTROL_TAG, shader_records
from test_nxs_archive import make_archive

VS, GS, PS = 1, 4, 5   # stage numbers in a shader's program header
A, B, C, D = (digit * 16 for digit in 'abcd')


def make_stage(kind, body):
    """(control, instructions, key) of a shader the reader accepts; kind None makes a compute shader"""
    code = bytearray(0x40) + body
    code[:4] = b'\x79\x56\x34\x12' if kind is None else b'\x78\x56\x34\x12'
    struct.pack_into('<I', code, 0x30, 0 if kind is None else kind << 10)
    control = bytearray(0x880)
    control[:8] = CONTROL_TAG
    struct.pack_into('<I', control, 0x704, len(code))
    return bytes(control), bytes(code), hashlib.sha256(bytes(control + code)).hexdigest()[:16]


def make_container(programs):
    """A shader container whose programs each hold the given stages"""
    header, table = 0x20, 0x50
    data = bytearray(table + len(programs) * 0x40)
    data[:8] = BNSH_MAGIC
    data[0xc:0xe] = b'\xff\xfe'
    struct.pack_into('<H', data, 0x16, header)
    data[header:header + 4] = b'grsc'
    struct.pack_into('<IQ', data, header + 0x1c, len(programs), table)
    for i, stages in enumerate(programs):
        program = len(data)
        data += bytes(0x38)
        struct.pack_into('<Q', data, table + i * 0x40 + 0x10, program)
        for slot, (control, code, _) in enumerate(stages):
            descriptor = len(data)
            data += bytes(0x20)
            struct.pack_into('<Q', data, program + 8 + slot * 8, descriptor)
            struct.pack_into('<QQII', data, descriptor + 8, len(data), len(data) + len(control), len(code), len(control))
            data += control + code
    struct.pack_into('<I', data, 0x1c, len(data))
    return bytes(data)


def make_executable(segment):
    data = bytearray(0x100)
    data[:4] = b'NSO0'
    struct.pack_into('<3I', data, 0x30, len(data), 0, len(segment))
    return bytes(data) + segment


class ProgramTests(unittest.TestCase):
    def setUp(self):
        self.v, self.g, self.f, self.c = (make_stage(kind, name) for kind, name in ((VS, b'v'), (GS, b'g'), (PS, b'f'), (None, b'c')))

    def test_stages_of_one_program_stay_together(self):
        v, g, f, c = self.v, self.g, self.f, self.c
        asset = make_container([[v, f], [v, g, f], [v], [f], [c]])
        self.assertEqual(list(P.asset_programs(asset)), [
            (v[2], '', f[2], 0), (v[2], g[2], f[2], 0), (v[2], '', '', 0), ('', '', f[2], 0), (c[2], '', '', P.FLAG_COMPUTE)])

    def test_shader_records_still_yield_every_stage(self):
        found = dict(shader_records(make_container([[self.v, self.f], [self.c]])))
        self.assertEqual({key: name for key, (name, _) in found.items()},
                         {self.v[2]: 'vs_archive.bin', self.f[2]: 'ps_archive.bin', self.c[2]: 'cs_archive.bin'})

    def test_unknown_stage_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'hs'):
            P.program_record({'vs': A, 'hs': B, 'ps': C})
        with self.assertRaises(ValueError):
            P.program_record({'cs': A, 'vs': B})

    def test_write_reads_archives_and_the_executable(self):
        with tempfile.TemporaryDirectory() as temp:
            game = Path(temp)
            (game / 'exefs').mkdir()
            (game / 'romfs' / 'Archive').mkdir(parents=True)
            (game / 'exefs' / 'main').write_bytes(make_executable(b'code data' + make_container([[self.v]])))
            shared = make_container([[self.v, self.f]])
            for name in ('one', 'two'):
                (game / 'romfs' / 'Archive' / f'{name}.nx.bea').write_bytes(make_archive(b'_SHARCPK', shared, compressed=True))
            out = game / 'cache' / 'pipeline-pairs.bin'
            P.write(game, out, 1)
            self.assertEqual(P.decode(out.read_bytes())[0], {
                (self.v[2], '', '', 0): {P.EXECUTABLE},
                (self.v[2], '', self.f[2], 0): {'one.nx.bea', 'two.nx.bea'}})
            self.assertEqual([path.name for path in out.parent.iterdir()], [out.name])


class ListFileTests(unittest.TestCase):
    PLACES = {(A, '', B, 0): {'x.nx.bea', 'y.nx.bea'}, (A, C, B, 0): {'y.nx.bea'},
              ('0' * 15 + '1', '', '', P.FLAG_COMPUTE): {P.EXECUTABLE}}

    def test_round_trip_is_stable(self):
        data = P.encode(self.PLACES)
        self.assertEqual(P.decode(data), (self.PLACES, {}))
        self.assertEqual(P.decode(P.encode(self.PLACES, {A: 6})), (self.PLACES, {A: 6}))
        self.assertEqual(P.encode(dict(reversed(self.PLACES.items()))), data)

    def test_damaged_lists_are_refused(self):
        data = P.encode(self.PLACES)
        for name, bad in (('short', data[:10]), ('magic', b'X' + data[1:]), ('version', data[:8] + b'\xff' + data[9:]),
                          ('records', data[:P.HEADER.size + 20]), ('names', data[:-1])):
            with self.subTest(name), self.assertRaises(ValueError):
                P.decode(bad)


class CompareTests(unittest.TestCase):
    def test_misses_have_causes_and_suffixes_are_ignored(self):
        places = {(A, '', B, 0): {'x'}, (C, '', D, 0): {'x'}, (C, '', '', 0): {'x'}, (D, '', '', P.FLAG_COMPUTE): {'x'}}
        e = 'e' * 16
        rows = [('G', A + '/v1c00:000', B + '/f4/t100', '-', '-', '-', '00'), ('G', C, '-', '-', '-', '-', '00'),
                ('G', A, D, '-', '-', '-', '00'), ('G', e, B, '-', '-', '-', '00'), ('G', A, '-', '-', '-', '-', '00'),
                ('C', D), ('C', e)]
        totals, causes, variants, missing = P.compare(places, rows)
        self.assertEqual(totals, {'graphics': 5, 'graphics predicted': 2, 'compute': 2, 'compute predicted': 1})
        self.assertEqual(causes, {'graphics: shaders known, never in one program': 2,
                                  'graphics: vertex shader not in the list': 1, 'compute: compute shader not in the list': 1})
        self.assertEqual(variants, {'/v': 1, '/f': 1, '/t': 1})
        self.assertEqual(missing, {'vertex': {e}, 'compute': {e}})

    def test_report_applies_the_coverage_floor(self):
        with tempfile.TemporaryDirectory() as temp:
            history = Path(temp) / 'pipelines-v1-test.tsv'
            history.write_text(f'{P.HISTORY_HEADER}gpu 8\nG\t{A}\t{B}\t-\t-\t-\t00\nG\t{A}\t{D}\t-\t-\t-\t00\nG\t{A}')
            for floor, expected in ((50, 0), (97, 1)):
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(P.report({(A, '', B, 0): {'x'}}, [history], None, floor), expected)


class ExtraOutputTests(unittest.TestCase):
    @staticmethod
    def module(storage, locations):
        """SPIR-V with one float vec4 variable per location"""
        def op(code, *words): return [(len(words) + 1) << 16 | code, *words]
        words = [0x07230203, 0x10300, 0, 100, 0] + op(15, 0, 1, 0)
        for location in locations: words += op(71, 10 + location, 30, location)
        words += op(22, 2, 32) + op(23, 3, 2, 4) + op(32, 4, storage, 3)
        for location in locations: words += op(59, 4, 10 + location, storage)
        return words

    def test_vertex_shader_needs_what_its_partners_read(self):
        self.assertEqual(P.varying_locations(self.module(3, [0, 2]), 3), (0b101, 0b101))
        with tempfile.TemporaryDirectory() as temp:
            for key, storage, locations in ((A, 3, [0]), (B, 1, [0]), (C, 1, [0, 1])):
                words = self.module(storage, locations)
                (Path(temp) / f'{key}.spv').write_bytes(struct.pack(f'<{len(words)}I', *words))
            places = {(A, '', B, 0): {'x'}, (A, '', C, 0): {'x'}, (A, '', D, 0): {'x'}}
            found = P.interfaces(places, Path(temp), 1)
        self.assertEqual(P.union_outputs(places, found), {A: 0b10})
        result = P.extra_outputs(places, found)
        self.assertEqual((result['pairs checked'], result['pairs not translated yet']), (2, 1))
        self.assertEqual((result['pairs needing extra outputs'], result['vertex shaders needing extra outputs']), (1, 1))
        self.assertEqual(result['vertex shaders with several different sets'], 1)


if __name__ == '__main__':
    unittest.main()
