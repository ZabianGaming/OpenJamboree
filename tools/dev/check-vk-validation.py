# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.

"""Report logged Vulkan validation errors for completed background replays."""

import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys


RECORD = re.compile(r'^\[\s*(\d+(?:\.\d+)?)\] (.*)$')
DEVICE = re.compile(r'^\[vk\] device: .*validation (on|off)$')
ROMFS = re.compile(r'^romfs: (.+) \(')
VUID = re.compile(r'\bVUID-[A-Za-z0-9_-]+\b')
DIAGNOSTIC = re.compile(r'^\[vk\] (?:(?P<error>\[RED\] validation):|validation warning:) ')
TOTALS = re.compile(r'\bvalidation errors (\d+) warnings (\d+)$')


def log_records(stream):
    """Keep Vulkan layer continuation lines with the message they describe."""
    record = None
    for line in stream:
        match = RECORD.match(line.rstrip('\r\n'))
        if match:
            if record:
                yield record
            record = (float(match[1]), [match[2]])
        elif record:
            record[1].append(line.rstrip('\r\n'))
    if record:
        yield record


def validate(replay, landmarks):
    log = replay / 'Jamboree.log'
    device = None
    exits = 0
    end = None
    reached = {}
    validation = {'errors': Counter(), 'warnings': Counter()}
    reported_totals = None

    with log.open(encoding='utf-8-sig', errors='replace') as stream:
        for timestamp, lines in log_records(stream):
            end = lines[0]
            if end == 'Exit.':
                exits += 1
            match = DEVICE.match(end)
            if match:
                if device is not None:
                    raise ValueError('expected exactly one Vulkan device record')
                device = match[1]
            loaded = ROMFS.match(end)
            if loaded and len(reached) < len(landmarks) and loaded[1] == landmarks[len(reached)]:
                reached[loaded[1]] = timestamp
            diagnostic = DIAGNOSTIC.match(end)
            if diagnostic:
                code = VUID.search('\n'.join(lines))
                kind = 'errors' if diagnostic['error'] else 'warnings'
                validation[kind][code[0] if code else 'without-vuid'] += 1
            if end.startswith('[vk] frame ') and (totals := TOTALS.search(end)):
                reported_totals = {'seconds': timestamp, 'errors': int(totals[1]), 'warnings': int(totals[2])}

    if device != 'on':
        raise ValueError('the log does not confirm Vulkan validation was enabled')
    if end != 'Exit.' or exits != 1:
        raise ValueError('the log does not show a single completed replay')
    if len(reached) != len(landmarks):
        raise ValueError(f'required RomFS landmark not reached in order: {landmarks[len(reached)]}')
    return {
        'replay': replay.name,
        'romfs_landmarks_s': reached,
        'logged_errors': sum(validation['errors'].values()),
        'logged_warnings': sum(validation['warnings'].values()),
        'errors_by_vuid': dict(sorted(validation['errors'].items())),
        'warnings_by_vuid': dict(sorted(validation['warnings'].items())),
        'latest_runtime_totals': reported_totals,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--landmark', action='append', default=[], help='required RomFS path, in order (repeatable)')
    parser.add_argument('replays', nargs='+', type=Path, help='folders containing Jamboree.log')
    args = parser.parse_args()
    if len(set(args.landmark)) != len(args.landmark):
        parser.error('landmark paths must be distinct')

    reports = []
    for replay in args.replays:
        try:
            reports.append(validate(replay, args.landmark))
        except (OSError, ValueError) as error:
            parser.error(f'{replay}: {error}')
    print(json.dumps(reports, indent=2))
    return int(any(report['logged_errors'] or (report['latest_runtime_totals'] or {}).get('errors') for report in reports))


if __name__ == '__main__':
    sys.exit(main())
