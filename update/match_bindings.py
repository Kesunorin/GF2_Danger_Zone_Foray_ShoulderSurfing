"""Offline, fail-closed migration matching. Never load or execute managed code.

The baseline contains only selected binding metadata and semantic hashes, not
game DLLs, disassembled instructions, fixed RVAs or an allow-list of versions.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct
from managed_code import ManagedCode
from dncil.cil.body.reader import read_method_body_from_bytes
from dncil.clr.token import Token
from dncil.cil.enums import OperandType

OBF = re.compile(r'(?<![A-Za-z0-9_])[A-Z]{11}(?![A-Za-z0-9_])')


def coarse(value):
    return OBF.sub('?', value)


def stable(value):
    return value if coarse(value) == value else ''


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=True,
                                    separators=(',', ':')).encode()).hexdigest()


def shape(c):
    return '\n'.join(sorted(['P:' + coarse(c['parent'])] + [
        'F:' + coarse(f['type']) + ':' + str(bool(f['flags'] & 16)).lower() + ':' + stable(f['name'])
        for f in c['fields']] + [
        'M:' + coarse(m['returnType'] + '(' + '|'.join(m['params']) + ')') + ':' + stable(m['name'])
        for m in c['methods']]))


def additive(old, new):
    a, b = Counter(old.split('\n')), Counter(new.split('\n'))
    return sum(a.values()) <= sum(b.values()) <= sum(a.values()) * 1.12 and not (a - b)


def binding_scope(baseline):
    if 'requiredTypes' not in baseline:
        return baseline
    required = set(baseline['requiredTypes'])
    required.update(entry['owner'] for entry in baseline['fields'] + baseline['methods'])
    signatures = [entry['type'] for entry in baseline['fields']]
    for entry in baseline['methods']:
        signatures.extend([entry['returnType']] + entry['params'])
    references = set(OBF.findall('|'.join(signatures)))
    types = [item for item in baseline['types'] if item['logical'] in required or item['name'] in references]
    missing = required - {item['logical'] for item in types}
    missing.update(references - {item['name'] for item in types})
    if missing:
        raise ValueError('Missing required baseline types: ' + ', '.join(sorted(missing)))
    return dict(baseline, types=types)


def related_shape(rows, candidate):
    common = sum((rows & candidate).values())
    return common * 10 >= sum(rows.values()) * 9 and common * 10 >= sum(candidate.values()) * 7


def normalized_token(value):
    if isinstance(value, str):
        return coarse(value)
    if isinstance(value, list):
        return [normalized_token(x) for x in value]
    if isinstance(value, dict):
        return {k: (stable(v) if k == 'name' else normalized_token(v)) for k, v in value.items()}
    return value


class Evidence:
    def __init__(self, assembly):
        self.image = ManagedCode(assembly)
        self.cache = {}
        self.sha256 = hashlib.sha256(self.image.data).hexdigest()
        self.names = defaultdict(list)
        for name in self.image.methods_by_type:
            self.names[name.rsplit('.', 1)[-1]].append(name)

    def disk_name(self, name):
        if name in self.image.methods_by_type:
            return name
        matches = self.names.get(name, [])
        return matches[0] if len(matches) == 1 else None

    def owner(self, name):
        if name in self.cache:
            return self.cache[name]
        methods, usages = [], defaultdict(list)
        disk_name = self.disk_name(name)
        for rid in self.image.methods_by_type.get(disk_name, []):
            info = self.image.token_detail(0x06000000 | rid)
            row = self.image.tables[6][rid - 1]
            result = dict(name=info['name'], returnType=info['result'], params=info['params'],
                          flags=row[2], code=None, token=info, uses=[])
            if row[0]:
                body = read_method_body_from_bytes(self.image.decrypted_body(rid))
                indices = {i.offset: n for n, i in enumerate(body.instructions)}
                indices[body.header_size + body.code_size] = len(body.instructions)
                instructions, fields = [], []
                for n, i in enumerate(body.instructions):
                    operand = i.operand
                    if isinstance(operand, Token):
                        detail = self.image.token_detail(operand.value)
                        if detail['kind'] in ('field', 'method'):
                            result['uses'].append((detail, n, i.opcode.name))
                        if detail['kind'] == 'field':
                            fields.append((detail, n, i.opcode.name))
                        operand = normalized_token(detail)
                    elif i.opcode.operand_type in (OperandType.InlineBrTarget, OperandType.ShortInlineBrTarget):
                        operand = indices[operand]
                    elif i.opcode.name == 'switch':
                        operand = [indices[x] for x in operand]
                    elif operand is not None and not isinstance(operand, (str, int, float, list)):
                        # dncil local/argument operands expose an index.
                        operand = {'index': operand.index}
                    instructions.append([i.opcode.name, operand])
                handlers = []
                for h in body.exception_handlers:
                    def at(x):
                        return -1 if x < 0 else indices[x + body.header_size]
                    handlers.append([h.exception_type, at(h.try_start), at(h.try_end),
                                     at(h.handler_start), at(h.handler_end), at(h.filter_start),
                                     normalized_token(self.image.token_detail(h.catch_type.value))
                                     if h.catch_type else None])
                locals_types = []
                if body.local_var_sig_tok:
                    sig = self.image.blob(self.image.tables[17][(body.local_var_sig_tok.value & 0xffffff) - 1][0])
                    count, pos = self.image.compressed(sig, 1)
                    for _ in range(count):
                        t, pos = self.image.type_signature(sig, pos)
                        locals_types.append(coarse(t))
                result['code'] = digest([instructions, handlers, locals_types])
                for detail, index, opcode in fields:
                    if detail['owner'] == disk_name:
                        usages[detail['name']].append([result['code'], index, opcode])
            methods.append(result)
        result = dict(methods=methods, fieldRoles={key: digest(sorted(value)) for key, value in usages.items()})
        self.cache[name] = result
        return result

    def usage_roles(self, names, anchors=False):
        def method_key(token):
            return (token['owner'], token['name'], token['result'], tuple(token['params']), token['static'])
        incoming = defaultdict(list)
        methods = [m for name in sorted(set(names)) for m in self.owner(name)['methods'] if m['code']]
        for m in methods:
            for token, index, opcode in m['uses']:
                if token['kind'] == 'method':
                    incoming[method_key(token)].append([m['code'], index, opcode])
        fields = defaultdict(list)
        for m in methods:
            callers = incoming[method_key(m['token'])]
            role = digest([m['code'], sorted(callers)])
            for token, index, opcode in m['uses']:
                if token['kind'] == 'field':
                    uses = fields[(token['owner'], token['name'])]
                    if anchors:
                        access = [m['code'], index, opcode]
                        uses.append(digest(access))
                        uses.extend(digest([access, caller]) for caller in callers)
                    else:
                        uses.append([role, index, opcode])
        if anchors:
            return {key: sorted(set(value)) for key, value in fields.items()}
        return {key: digest(sorted(value)) for key, value in fields.items()}


def member_key(m):
    return (m['name'], tuple(m['params']), m['returnType'], m['flags'])


def attach_evidence(c, evidence):
    c = json.loads(json.dumps(c))
    c['shape'] = shape(c)
    if c['image'] != 'Assembly-CSharp.dll' or not evidence.disk_name(c['name']):
        return c
    data = evidence.owner(c['name'])
    # CLR generics use !n in CLI and named parameters in runtime metadata.
    # Join by unique name+arity+staticness; duplicate overloads use exact CLI types.
    for m in c['methods']:
        matches = [x for x in data['methods'] if x['name'] == m['name'] and
                   len(x['params']) == len(m['params']) and bool(x['flags'] & 16) == bool(m['flags'] & 16)]
        if len(matches) > 1:
            matches = [x for x in matches if x['params'] == m['params'] and x['returnType'] == m['returnType']]
        if len(matches) == 1:
            m['code'] = matches[0]['code']
    for f in c['fields']:
        f['role'] = data['fieldRoles'].get(f['name'])
    return c


def make_baseline(profile, metadata, assembly, required_types, source):
    live = {c['name']: c for c in metadata['classes'] if not c.get('skipped')}
    evidence = Evidence(assembly)
    types = []
    for t in profile['types']:
        c = attach_evidence(live[t['target']], evidence)
        types.append(dict(logical=t['name'], **c))
    roles = evidence.usage_roles([item['name'] for item in types if item['image'] == 'Assembly-CSharp.dll'],
                                 anchors=True)
    owners = {item['logical']: evidence.disk_name(item['name']) for item in types}
    fields = [dict(field, anchors=roles.get((owners[field['owner']], field['target']), []))
              for field in profile['fields']]
    return binding_scope(dict(schema=2, source=source, requiredTypes=required_types,
                              assemblySha256=evidence.sha256, types=types, fields=fields, methods=profile['methods']))


class Matcher:
    def __init__(self, baseline, metadata, evidence):
        if not metadata.get('complete'):
            raise ValueError('Incomplete or bounded metadata capture; no migration written')
        baseline = binding_scope(baseline)
        self.baseline, self.evidence = baseline, evidence
        self.scoped = baseline.get('schema') == 2
        self.required_methods = defaultdict(list)
        for method in baseline['methods']:
            self.required_methods[method['owner']].append(method)
        counts = Counter(c['name'] for c in metadata['classes'])
        self.live = {c['name']: c for c in metadata['classes'] if not c.get('skipped') and counts[c['name']] == 1}
        self.old = {c['name']: c for c in baseline['types']}
        self.candidates, self.mapping, self.inverse = {}, {}, {}
        groups = defaultdict(list)
        for c in self.live.values():
            c['shape'] = shape(c)
            groups[(c['image'], c['shape'])].append(c['name'])
        sizes = defaultdict(list)
        for (image, s), names in groups.items():
            sizes[(image, len(s.split('\n')))].append((s, Counter(s.split('\n')), names))
        for b in baseline['types']:
            # Same assembly identity is an optimization for repeat runs, never
            # a compatibility gate. Unknown versions still run the matcher.
            named = self.live.get(b['name'])
            if stable(b['name']) == b['name']:
                choices = [b['name']] if named and named['image'] == b['image'] and (
                    additive(b['shape'], named['shape']) or self.scoped and
                    related_shape(Counter(b['shape'].splitlines()), Counter(named['shape'].splitlines()))) else []
            elif baseline['assemblySha256'] == evidence.sha256 and b['name'] in self.live:
                choices = [b['name']] if self.live[b['name']]['shape'] == b['shape'] else []
            else:
                choices = list(groups.get((b['image'], b['shape']), []))
                rows = Counter(b['shape'].split('\n'))
                size = sum(rows.values())
                lower, upper = (size * 9 // 10, size * 10 // 7) if self.scoped else (size, int(size * 1.12))
                for count in range(lower, upper + 1):
                    for candidate_shape, candidate_rows, names in sizes[(b['image'], count)]:
                        if candidate_shape != b['shape'] and (not (rows - candidate_rows) and count <= size * 1.12 or
                                self.scoped and size >= 16 and related_shape(rows, candidate_rows)):
                            choices.extend(names)
            if len(choices) > 512:
                raise ValueError('Too many indistinguishable candidates for ' + b['logical'])
            self.candidates[b['name']] = set(choices)

    def translated(self, value, current=False):
        names = self.inverse if current else self.mapping
        def token(m):
            s = m.group()
            if s in names:
                return '@' + (self.inverse[s] if current else s)
            return '?'
        return OBF.sub(token, value)

    def field_choices(self, old, current, check_role=True):
        return [f for f in current['fields'] if f['flags'] == old['flags'] and
                self.translated(f['type'], True) == self.translated(old['type']) and
                stable(old['name']) == stable(f['name']) and
                (not check_role or not old.get('role') or f.get('role') == old['role'])]

    def method_choices(self, old, current):
        return [m for m in current['methods'] if m['flags'] == old['flags'] and
                self.translated(m['returnType'], True) == self.translated(old['returnType']) and
                [self.translated(x, True) for x in m['params']] == [self.translated(x) for x in old['params']] and
                (not stable(old['name']) or m['name'] == old['name']) and
                (not old.get('code') or m.get('code') == old['code'])]

    def viable(self, b, c):
        if b['image'] != c['image'] or self.translated(b['parent']) != self.translated(c['parent'], True):
            return False
        if self.scoped:
            for required in self.required_methods[b['logical']]:
                method = next(item for item in b['methods'] if item['name'] == required['target'] and
                              item['params'] == required['params'] and item['returnType'] == required['returnType'])
                if not method.get('code') or not self.method_choices(method, c):
                    return False
            if b['parent'] == 'System.Enum':
                literals = {field['name'] for field in c['fields'] if field['flags'] & 64 and field['type'] == c['name']}
                return b['instanceSize'] == c['instanceSize'] and set(b.get('requiredLiterals', [])) <= literals and any(
                    field['name'] == 'value__' and self.field_choices(field, c) for field in b['fields'])
            def fingerprints(owner):
                return Counter((method['flags'], stable(method['name']), method['code'])
                               for method in owner['methods'] if method.get('code'))
            before = fingerprints(b)
            unchanged = sum((before & fingerprints(c)).values())
            if before and unchanged * 2 < sum(before.values()):
                return False
            if not additive(b['shape'], c['shape']) and unchanged < 5:
                return False
            return True
        # Require injective full member coverage. Duplicate baseline members
        # must remain duplicates; an added member cannot replace removed roles.
        def cover(old, new, kind):
            def key(member, current):
                types = ([member['type']] if kind == 'fields' else
                         [member['returnType']] + member['params'])
                return (member['flags'], stable(member['name']),
                        tuple(self.translated(t, current) for t in types))
            a, z = defaultdict(Counter), defaultdict(Counter)
            role = 'role' if kind == 'fields' else 'code'
            for member in old:
                a[key(member, False)][member.get(role)] += 1
            for member in new:
                z[key(member, True)][member.get(role)] += 1
            for signature, counts in a.items():
                available = z[signature]
                if sum(counts.values()) > sum(available.values()):
                    return False
                if any(n > available[r] for r, n in counts.items() if r is not None):
                    return False
            return True
        return cover(b['fields'], c['fields'], 'fields') and cover(b['methods'], c['methods'], 'methods')

    def propagate(self):
        changed = False
        unresolved = {name for name, choices in self.candidates.items() if len(choices) != 1}
        def relate(old, new):
            nonlocal changed
            a, z = OBF.findall(old), OBF.findall(new)
            if len(a) != len(z) or coarse(old) != coarse(new):
                return
            for x, y in zip(a, z):
                if x not in self.candidates:
                    continue
                remaining = self.candidates[x] & {y}
                if remaining != self.candidates[x]:
                    self.candidates[x] = remaining
                    changed = True
        # A confirmed owner and a unique full typed member relation determine
        # the referenced type, even when that enum/marker has a common shape.
        # Never use the member's declaration index or offset as evidence.
        for old, target in self.mapping.items():
            b, c = self.old[old], self.live[target]
            relate(b['parent'], c['parent'])
            for f in b['fields']:
                if not unresolved.intersection(OBF.findall(f['type'])):
                    continue
                types = {x['type'] for x in self.field_choices(f, c)}
                if len(types) == 1:
                    relate(f['type'], next(iter(types)))
            for m in b['methods']:
                if not unresolved.intersection(OBF.findall(m['returnType'] + '|' + '|'.join(m['params']))):
                    continue
                signatures = {(x['returnType'], tuple(x['params'])) for x in self.method_choices(m, c)}
                if len(signatures) == 1:
                    result, params = next(iter(signatures))
                    relate(m['returnType'], result)
                    for a, z in zip(m['params'], params):
                        relate(a, z)
        return changed

    def solve(self):
        changed = True
        while changed:
            changed = False
            for name, choices in self.candidates.items():
                b = self.old[name]
                remaining = set()
                for candidate in choices:
                    c = self.live[candidate]
                    if '_evidence' not in c:
                        c = attach_evidence(c, self.evidence)
                        c['_evidence'] = True
                        self.live[candidate] = c
                    if self.viable(b, c):
                        remaining.add(candidate)
                if remaining != choices:
                    self.candidates[name] = remaining
                    changed = True
                if not remaining:
                    raise ValueError('No verified type candidate: ' + b['logical'] + ' (' + name + ')')
                if len(remaining) == 1 and name not in self.mapping:
                    target = next(iter(remaining))
                    if target in self.mapping.values():
                        raise ValueError('Two logical types map to the same current type: ' + target)
                    self.mapping[name] = target
                    self.inverse[target] = name
                    changed = True
            if self.propagate():
                changed = True
        ambiguous = {self.old[k]['logical']: len(v) for k, v in self.candidates.items() if len(v) != 1}
        if ambiguous:
            raise ValueError('Ambiguous types; manual maintenance required: ' + json.dumps(ambiguous, sort_keys=True))
        profile = dict(types=[], fields=[], methods=[])
        logical = {c['logical']: c for c in self.baseline['types']}
        for b in self.baseline['types']:
            c = self.live[self.mapping[b['name']]]
            profile['types'].append(dict(name=b['logical'], target=c['name'], image=c['image'], shape=c['shape']))
        if hasattr(self.evidence, 'usage_roles'):
            owners = [self.mapping[item['name']] for item in self.baseline['types'] if item['image'] == 'Assembly-CSharp.dll']
            roles = self.evidence.usage_roles(owners, anchors=True) if self.scoped else self.evidence.usage_roles(owners)
            for b in self.baseline['types']:
                c = self.live[self.mapping[b['name']]]
                for f in c['fields']:
                    key = self.evidence.disk_name(c['name']), f['name']
                    if self.scoped:
                        f['anchors'] = roles.get(key, [])
                    else:
                        f['usageRole'] = roles.get(key, digest([]))
        selected = set()
        for f in self.baseline['fields']:
            b = logical[f['owner']]
            old = next(x for x in b['fields'] if x['name'] == f['target'])
            c = self.live[self.mapping[b['name']]]
            matches = self.field_choices(old, c)
            if self.scoped and len(matches) != 1 and f.get('anchors') and not f.get('exactRole'):
                candidates = self.field_choices(old, c, check_role=False)
                frequency = Counter(anchor for item in candidates for anchor in item.get('anchors', []))
                distinct = {anchor for anchor in f['anchors'] if frequency[anchor] == 1}
                matches = [item for item in candidates if distinct.intersection(item.get('anchors', []))]
            if old.get('usageRole'):
                matches = [x for x in matches if x.get('usageRole') == old['usageRole']]
            # Same known bytes may keep their names; for future updates a
            # repeated primitive requires a unique field-use role, not offset.
            if self.evidence.sha256 == self.baseline['assemblySha256']:
                matches = [x for x in matches if x['name'] == old['name']]
            if len(matches) != 1:
                raise ValueError('Ambiguous required field: ' + f['owner'] + '.' + f['name'])
            current = matches[0]
            identity = (c['name'], current['name'])
            if identity in selected:
                raise ValueError('Two logical fields map to the same current field: ' + '.'.join(identity))
            selected.add(identity)
            if current['offset'] < 0 or (not current['flags'] & 16 and
                                       not 16 <= current['offset'] <= c['instanceSize'] - 1):
                raise ValueError('Required field outside current owner')
            profile['fields'].append(dict(owner=f['owner'], name=f['name'], target=current['name'],
                                          type=current['type'], flags=current['flags'], offset=current['offset']))
        for m in self.baseline['methods']:
            b = logical[m['owner']]
            old = next(x for x in b['methods'] if x['name'] == m['target'] and
                       x['params'] == m['params'] and x['returnType'] == m['returnType'])
            c = self.live[self.mapping[b['name']]]
            matches = self.method_choices(old, c)
            if len(matches) != 1:
                raise ValueError('Ambiguous required method: ' + m['owner'] + '.' + m['name'])
            current = matches[0]
            profile['methods'].append(dict(owner=m['owner'], name=m['name'], target=current['name'],
                                           returnType=current['returnType'], params=current['params'], flags=current['flags']))
        return profile


def header(profile):
    q = lambda s: json.dumps(s, ensure_ascii=True)
    lines = ['#pragma once', '// Generated by update/match_bindings.py; full runtime guards remain mandatory.',
             'namespace runtime {',
             'struct MigrationType { const char *name,*target,*image,*shape; };',
             'struct MigrationField { const char *owner,*name,*target,*type; int flags,offset; };',
             'struct MigrationMethod { const char *owner,*name,*target,*result,*params; unsigned flags; };',
             'inline const MigrationType migrationTypes[] = {']
    for t in profile['types']:
        lines.append('    {' + ','.join(q(t[k]) for k in ('name', 'target', 'image', 'shape')) + '},')
    lines += ['};', 'inline const MigrationField migrationFields[] = {']
    for f in profile['fields']:
        lines.append('    {' + ','.join(q(f[k]) for k in ('owner', 'name', 'target', 'type')) +
                     ',' + str(f['flags']) + ',' + str(f['offset']) + '},')
    lines += ['};', 'inline const MigrationMethod migrationMethods[] = {']
    for m in profile['methods']:
        lines.append('    {' + ','.join(q(x) for x in (m['owner'], m['name'], m['target'], m['returnType'], '|'.join(m['params']))) +
                     ',' + str(m['flags']) + '},')
    return '\n'.join(lines + ['};', '} // namespace runtime', ''])


def profile_bytes(profile, baseline_hash, assembly_hash, pid, process_birth):
    if not 0 < pid <= 0xffffffff or not 0 < process_birth <= 0xffffffffffffffff:
        raise ValueError('External profile requires a current process lifetime')
    data = bytearray(struct.pack('<8sIIQ', b'GF2BIND1', 1, pid, process_birth))
    def text(value):
        encoded = value.encode('utf-8')
        if len(encoded) > 512 * 1024 or '\0' in value:
            raise ValueError('External profile string bound')
        data.extend(struct.pack('<I', len(encoded)))
        data.extend(encoded)
    text(baseline_hash)
    text(assembly_hash)
    data.extend(struct.pack('<III', *(len(profile[k]) for k in ('types', 'fields', 'methods'))))
    for t in profile['types']:
        for k in ('name', 'target', 'image', 'shape'): text(t[k])
    for f in profile['fields']:
        for k in ('owner', 'name', 'target', 'type'): text(f[k])
        data.extend(struct.pack('<II', f['flags'], f['offset']))
    for m in profile['methods']:
        for value in (m['owner'], m['name'], m['target'], m['returnType'], '|'.join(m['params'])): text(value)
        data.extend(struct.pack('<I', m['flags']))
    if len(data) > 4 * 1024 * 1024:
        raise ValueError('External profile size bound')
    return bytes(data)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--baseline', type=Path, required=True)
    p.add_argument('--metadata', type=Path, required=True)
    p.add_argument('--assembly', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--report', type=Path, required=True)
    p.add_argument('--format', choices=('header', 'profile'), default='header')
    p.add_argument('--expected-pid', type=int)
    p.add_argument('--process-birth', type=int)
    p.add_argument('--expected-assembly-hash')
    args = p.parse_args()
    report = dict(schema=1, success=False, gameWrites=False, gameMethodCalls=False)
    try:
        baseline = json.loads(args.baseline.read_text('utf-8'))
        metadata = json.loads(args.metadata.read_text('utf-8'))
        if args.format == 'profile' and (metadata.get('pid') != args.expected_pid or
                                         metadata.get('processBirth') != args.process_birth):
            raise ValueError('Metadata belongs to another process lifetime')
        evidence = Evidence(args.assembly)
        if args.expected_assembly_hash and evidence.sha256 != args.expected_assembly_hash:
            raise ValueError('Managed resource changed during matching')
        report.update(assembly=str(args.assembly), assemblySha256=evidence.sha256,
                      baselineSha256=baseline['assemblySha256'], pid=metadata.get('pid'))
        matcher = Matcher(baseline, metadata, evidence)
        profile = matcher.solve()
        if args.format == 'profile':
            args.output.write_bytes(profile_bytes(profile, baseline['assemblySha256'], evidence.sha256,
                                                   args.expected_pid, args.process_birth))
        else:
            args.output.write_text(header(profile), 'utf-8')
        report.update(success=True, counts={k: len(v) for k, v in profile.items()},
                      mapping=matcher.mapping, gameplayVerified=False, format=args.format,
                      processBirth=metadata.get('processBirth'))
        print('Verified migration:', report['counts'])
    except Exception as e:
        report['error'] = str(e)
        print('Update stopped:', e)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', 'utf-8')
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
