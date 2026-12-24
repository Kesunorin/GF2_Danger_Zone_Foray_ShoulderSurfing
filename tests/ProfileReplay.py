"""Replay saved real metadata through one unchanged external-profile reader.

Historical CIL bytes were not archived: this verifies saved matching results,
not a fresh semantic match or execution of an older game build.
"""
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
sys.path[:0] = [str(Path(__file__).resolve().parents[1] / 'update'),
               str(Path(__file__).resolve().parents[1] / '.cache/matcher/python-deps'),
               str(Path(__file__).resolve().parents[1] / '.cache/update/python-deps')]
from match_bindings import profile_bytes

ROOT = Path(__file__).resolve().parents[1]
SAMPLES = [('20261215-164630-768', 1784), ('20261224-000445-229', 18004), ('20261224-232454-516', 13024)]


def read_header(path):
    source = path.read_text('utf-8-sig')
    profile = {}
    columns = {'types': ('name', 'target', 'image', 'shape'),
               'fields': ('owner', 'name', 'target', 'type', 'flags', 'offset'),
               'methods': ('owner', 'name', 'target', 'returnType', 'params', 'flags')}
    for kind in columns:
        body = re.search(r'migration' + kind.capitalize() + r'\[\]\s*=\s*\{(.*?)\n\};', source, re.S)[1]
        rows = re.findall(r'^\s*\{(.*)\},?\s*$', body, re.M)
        profile[kind] = [dict(zip(columns[kind], json.loads('[' + row + ']'))) for row in rows]
    for m in profile['methods']:
        m['params'] = m['params'].split('|') if m['params'] else []
    return profile


def metadata_bytes(metadata, profile):
    all_classes = {c['name']: c for c in metadata['classes']}
    selected = {}
    def add(name, image):
        if not name or name in selected: return
        c = all_classes.get(name, dict(name=name, image=image, parent='', instanceSize=16, fields=[], methods=[]))
        selected[name] = c
        add(c['parent'], image)
    for t in profile['types']: add(t['target'], t['image'])
    data = bytearray(b'GF2META1')
    def word(n): data.extend(struct.pack('<I', n & 0xffffffff))
    def text(s):
        value = s.encode('utf-8'); word(len(value)); data.extend(value)
    word(len(selected))
    for c in selected.values():
        for k in ('image', 'name', 'parent'): text(c[k])
        word(c['instanceSize']); word(len(c['fields'])); word(len(c['methods']))
        for f in c['fields']:
            text(f['name']); text(f['type']); word(f['flags']); word(f['offset'])
        for m in c['methods']:
            text(m['name']); text(m['returnType']); word(m['flags']); word(len(m['params']))
            for p in m['params']: text(p)
    return data


def main():
    destination = ROOT / '.cache/v59-replay'
    destination.mkdir(exist_ok=True)
    results = []
    for sample, pid in SAMPLES:
        directory = ROOT / '.cache/update' / sample
        profile = read_header(directory / 'BindingMigration.h')
        report = json.loads((directory / 'matching.json').read_text('utf-8-sig'))
        assert report['success'] and {k: len(v) for k, v in profile.items()} == dict(types=51, fields=79, methods=10)
        metadata = json.loads((directory / 'collector' / f'metadata-{pid}.json').read_text('utf-8'))
        binding = destination / (sample + '.bindings')
        fixture = destination / (sample + '.metadata')
        binding.write_bytes(profile_bytes(profile, report['baselineSha256'], report['assemblySha256'], 77, 555))
        fixture.write_bytes(metadata_bytes(metadata, profile))
        subprocess.run([str(ROOT / '.cache/verification/BindingProfileTest.exe'), str(binding), str(fixture)], check=True)
        results.append(dict(sample=sample, assemblySha256=report['assemblySha256'], counts=report['counts'],
                            savedMetadataReplay=True, freshHistoricalSemanticMatch=False, historicalGameExecution=False))
    (destination / 'results.json').write_text(json.dumps(results, indent=2) + '\n', 'utf-8')
    print('Three saved real metadata samples passed using one unchanged executable.')


if __name__ == '__main__': main()
