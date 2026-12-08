#!/usr/bin/env python3
"""Write a diagnostic fragment shader that displays a sample or intermediate RGB values."""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nxs_spv as S
from nxshader import vk_tool


def fragment_output(module):
    entries = module.entry_points()
    if len(entries) != 1 or entries[0]['model'] != 4:
        raise ValueError('expected a module with one fragment entry point')
    entry = entries[0]
    targets = []
    for var, storage, pointer in module.global_vars():
        ty = module.inst(pointer)
        if (storage == S.SC_Output and var in entry['interface']
                and module.deco(var, S.DecLocation) == [0]
                and module.deco(var, S.DecIndex) in (None, [0])
                and module.deco(var, S.DecComponent) in (None, [0])
                and ty and (ty[0] & 0xffff) == S.OpTypePointer):
            targets.append((var, ty[3]))
    if len(targets) != 1 or module.type_desc(targets[0][1]) != {
            't': 'vec', 'n': 4, 'of': {'t': 'float', 'w': 32}}:
        raise ValueError('expected one vec4 colour output at location zero')
    target, colour_type = targets[0]
    begin, end = module.function_range(entry['func'])
    returns = [index for index in range(begin, end) if module.op(index) == S.OpReturn]
    if not returns:
        raise ValueError('fragment entry point has no return to write a probe colour')
    return target, colour_type, begin, end, returns


def sample_probe(data, binding, site=None):
    module = S.Module(data)
    target, colour_type, begin, end, returns = fragment_output(module)
    samplers = [var for var, storage, pointer in module.global_vars()
                if storage == S.SC_UniformConstant and module.deco(var, S.DecDescriptorSet) == [0]
                and module.deco(var, S.DecBinding) == [binding]
                and module.type_desc(pointer)['of']['t'] == 'sampled_image']
    if len(samplers) != 1:
        raise ValueError('expected a scalar combined image sampler at the requested set-zero binding')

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
    sample = samples[chosen - 1]
    for index in reversed(returns):
        original, rgb = module.new_id(), module.new_id()
        module.ins[index:index] = [
            [4 << 16 | S.OpLoad, colour_type, original, target],
            [9 << 16 | S.OpVectorShuffle, colour_type, rgb, sample, original, 0, 1, 2, 7],
            [3 << 16 | S.OpStore, target, rgb],
        ]
    return module.bytes()


def rgb_probe(data, channels):
    module = S.Module(data)
    target, colour_type, _, _, returns = fragment_output(module)
    component_type = module.inst(colour_type)[2]
    for value in channels:
        definition = module.inst(value)
        if (definition is None or (definition[0] & 0xffff) not in S.RESULT_TYPED
                or definition[1] != component_type):
            raise ValueError(f'expected a float32 value at %{value}')

    for index in reversed(returns):
        original, alpha, colour = module.new_id(), module.new_id(), module.new_id()
        module.ins[index:index] = [
            [4 << 16 | S.OpLoad, colour_type, original, target],
            [5 << 16 | S.OpCompositeExtract, component_type, alpha, original, 3],
            [7 << 16 | S.OpCompositeConstruct, colour_type, colour, *channels, alpha],
            [3 << 16 | S.OpStore, target, colour],
        ]
    return module.bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new SPIR-V file for an isolated replay')
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--binding', type=int, help='set-zero combined sampler binding')
    source.add_argument('--rgb-values', type=int, nargs=3, metavar=('R', 'G', 'B'),
                        help='three numeric SPIR-V result IDs of float32 values')
    parser.add_argument('--site', type=int, help='one-based sample site in instruction order')
    args = parser.parse_args()
    if args.site is not None and args.binding is None:
        parser.error('--site requires --binding')
    try:
        validator = vk_tool('spirv-val')
        if not validator:
            raise FileNotFoundError('SPIRV-Tools (spirv-val) is required')
        if args.output.exists():
            raise FileExistsError(f'output already exists: {args.output}')
        data = args.source.read_bytes()
        if args.rgb_values is not None:
            data = rgb_probe(data, args.rgb_values)
            label = 'RGB values ' + ', '.join(f'%{value}' for value in args.rgb_values)
        else:
            data = sample_probe(data, args.binding, args.site)
            label = f'binding {args.binding}'
        with tempfile.TemporaryDirectory(prefix='nxs_sample_probe_') as folder:
            candidate = Path(folder) / 'probe.spv'
            candidate.write_bytes(data)
            run = subprocess.run([validator, '--target-env', 'vulkan1.3', str(candidate)],
                                 text=True, capture_output=True, check=False)
            if run.returncode:
                raise ValueError(f'probe did not validate; choose values available at every return\n{run.stderr.strip()}')
        with args.output.open('xb') as stream:
            stream.write(data)
    except (OSError, ValueError, KeyError, IndexError) as error:
        parser.exit(1, f'Fragment probe failed: {error}\n')
    print(f'Wrote validated fragment probe for {label} to {args.output}')


if __name__ == '__main__':
    main()
