#!/usr/bin/env python3
"""Write a diagnostic fragment shader that displays one sampled texture value."""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nxs_spv as S
from nxshader import vk_tool


def sample_probe(data, binding, site=None):
    module = S.Module(data)
    entries = module.entry_points()
    if len(entries) != 1 or entries[0]['model'] != 4:
        raise ValueError('expected a module with one fragment entry point')
    entry = entries[0]
    targets = []
    samplers = []
    for var, storage, pointer in module.global_vars():
        ty = module.inst(pointer)
        if (storage == S.SC_Output and var in entry['interface']
                and module.deco(var, S.DecLocation) == [0]
                and module.deco(var, S.DecIndex) in (None, [0])
                and module.deco(var, S.DecComponent) in (None, [0])
                and ty and (ty[0] & 0xffff) == S.OpTypePointer):
            targets.append((var, ty[3]))
        if (storage == S.SC_UniformConstant and module.deco(var, S.DecDescriptorSet) == [0]
                and module.deco(var, S.DecBinding) == [binding]
                and module.type_desc(pointer)['of']['t'] == 'sampled_image'):
            samplers.append(var)
    if len(targets) != 1 or module.type_desc(targets[0][1]) != {
            't': 'vec', 'n': 4, 'of': {'t': 'float', 'w': 32}}:
        raise ValueError('expected one vec4 colour output at location zero')
    if len(samplers) != 1:
        raise ValueError('expected a scalar combined image sampler at the requested set-zero binding')

    target, colour_type = targets[0]
    begin, end = module.function_range(entry['func'])
    loads = {ins[2] for ins in module.ins[begin:end]
             if (ins[0] & 0xffff) == S.OpLoad and ins[3] == samplers[0]}
    # OpImageSampleImplicitLod and OpImageSampleExplicitLod return the original sampled vec4.
    samples = [ins[2] for ins in module.ins[begin:end]
               if (ins[0] & 0xffff) in (87, 88) and ins[1] == colour_type and ins[3] in loads]
    if not samples:
        raise ValueError(f'found no direct vec4 samples at binding {binding}')
    if site is None and len(samples) != 1:
        raise ValueError(f'found {len(samples)} direct sample sites at binding {binding}; select one with --site')
    chosen = 1 if site is None else site
    if not 1 <= chosen <= len(samples):
        raise ValueError(f'sample site must be between 1 and {len(samples)}')
    returns = [index for index in range(begin, end) if module.op(index) == S.OpReturn]
    if not returns:
        raise ValueError('fragment entry point has no return to write a sampled colour')
    sample = samples[chosen - 1]
    for index in reversed(returns):
        original, rgb = module.new_id(), module.new_id()
        module.ins[index:index] = [
            [4 << 16 | S.OpLoad, colour_type, original, target],
            [9 << 16 | S.OpVectorShuffle, colour_type, rgb, sample, original, 0, 1, 2, 7],
            [3 << 16 | S.OpStore, target, rgb],
        ]
    return module.bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new SPIR-V file for an isolated replay')
    parser.add_argument('--binding', type=int, required=True, help='set-zero combined sampler binding')
    parser.add_argument('--site', type=int, help='one-based sample site in instruction order')
    args = parser.parse_args()
    try:
        validator = vk_tool('spirv-val')
        if not validator:
            raise FileNotFoundError('SPIRV-Tools (spirv-val) is required')
        if args.output.exists():
            raise FileExistsError(f'output already exists: {args.output}')
        data = sample_probe(args.source.read_bytes(), args.binding, args.site)
        with tempfile.TemporaryDirectory(prefix='nxs_sample_probe_') as folder:
            candidate = Path(folder) / 'probe.spv'
            candidate.write_bytes(data)
            run = subprocess.run([validator, '--target-env', 'vulkan1.3', str(candidate)],
                                 text=True, capture_output=True, check=False)
            if run.returncode:
                raise ValueError(f'probe did not validate; try a sample reached on every return\n{run.stderr.strip()}')
        with args.output.open('xb') as stream:
            stream.write(data)
    except (OSError, ValueError, KeyError, IndexError) as error:
        parser.exit(1, f'Sample probe failed: {error}\n')
    print(f'Wrote validated sample probe for binding {args.binding} to {args.output}')


if __name__ == '__main__':
    main()
