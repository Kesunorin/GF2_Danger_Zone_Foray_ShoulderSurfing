"""Semantic migration fixtures: renaming is not field/method declaration order."""
import copy
import json
from pathlib import Path
import sys
import unittest
sys.path[:0] = [str(Path(__file__).resolve().parents[1] / 'update'),
               str(Path(__file__).resolve().parents[1] / '.cache/matcher/python-deps'),
               str(Path(__file__).resolve().parents[1] / '.cache/update/python-deps'),
               str(Path(__file__).resolve().parents[1] / '.cache/python-deps')]
from match_bindings import Matcher, shape


class Evidence:
    sha256 = 'new-resource-identity'


def fixture():
    old = dict(logical='LogicalAim', name='AAAAAAAAAAA', image='Assembly-CSharp.dll',
               parent='System.Object', instanceSize=64, fields=[
                   dict(name='BBBBBBBBBBB', type='System.Single', flags=1, offset=16, role='range'),
                   dict(name='CCCCCCCCCCC', type='System.Single', flags=1, offset=20, role='sensitivity')],
               methods=[dict(name='DDDDDDDDDDD', returnType='UnityEngine.Vector3', params=[], flags=129, code='origin'),
                        dict(name='EEEEEEEEEEE', returnType='UnityEngine.Vector3', params=[], flags=129, code='direction')] +
                       [dict(name='Stable' + str(n), returnType='System.Void', params=[], flags=129, code=str(n)) for n in range(6)])
    old['shape'] = shape(old)
    baseline = dict(schema=1, assemblySha256='old-resource-identity', types=[old], fields=[
        dict(owner='LogicalAim', name='LogicalRange', target='BBBBBBBBBBB')], methods=[
        dict(owner='LogicalAim', name='LogicalOrigin', target='DDDDDDDDDDD', returnType='UnityEngine.Vector3', params=[])])
    new = copy.deepcopy(old)
    new['name'] = 'FFFFFFFFFFF'
    new['fields'][0].update(name='GGGGGGGGGGG', offset=32)
    new['fields'][1].update(name='HHHHHHHHHHH', offset=36)
    new['methods'][0]['name'] = 'IIIIIIIIIII'
    new['methods'][1]['name'] = 'JJJJJJJJJJJ'
    new['fields'].reverse()
    new['methods'].reverse()
    new['_evidence'] = True
    return baseline, dict(complete=True, classes=[new])


def scoped_fixture():
    baseline, metadata = fixture()
    baseline.update(schema=2, requiredTypes=[])
    baseline['fields'][0].update(type='System.Single', anchors=['shared', 'caller'])
    return baseline, metadata


class ScopedMigration(unittest.TestCase):
    def test_repeated_updates_separate_same_signature_getters_by_code(self):
        baseline, metadata = scoped_fixture()
        baseline['methods'].append(dict(owner='LogicalAim', name='LogicalDirection',
                                        target='EEEEEEEEEEE', returnType='UnityEngine.Vector3', params=[]))
        for owner, origin, direction in [('KKKKKKKKKKK', 'LLLLLLLLLLL', 'MMMMMMMMMMM'),
                                          ('NNNNNNNNNNN', 'OOOOOOOOOOO', 'PPPPPPPPPPP')]:
            current = copy.deepcopy(metadata)
            aim = current['classes'][0]
            aim['name'] = owner
            aim['methods'].reverse()
            for method in aim['methods']:
                if method['code'] == 'origin': method['name'] = origin
                if method['code'] == 'direction': method['name'] = direction
            profile = Matcher(baseline, current, Evidence()).solve()
            targets = {method['name']: method['target'] for method in profile['methods']}
            self.assertEqual(targets, {'LogicalOrigin': origin, 'LogicalDirection': direction})

    def test_duplicate_semantic_getter_is_rejected(self):
        baseline, metadata = scoped_fixture()
        origin = next(method for method in metadata['classes'][0]['methods'] if method['code'] == 'origin')
        duplicate = dict(origin, name='KKKKKKKKKKK')
        metadata['classes'][0]['methods'].append(duplicate)
        with self.assertRaisesRegex(ValueError, 'Ambiguous required method'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_unused_table_does_not_block_an_updated_owner(self):
        baseline, metadata = scoped_fixture()
        baseline['types'].append(dict(logical='UnrelatedTable', name='LLLLLLLLLLL', image='StaticTable.dll'))
        metadata['classes'][0]['methods'][0]['code'] = 'unrelated-change'
        result = Matcher(baseline, metadata, Evidence()).solve()
        self.assertEqual([item['name'] for item in result['types']], ['LogicalAim'])

    def test_required_type_and_nested_signature_are_mandatory(self):
        baseline, metadata = scoped_fixture()
        baseline['requiredTypes'] = ['MissingClass']
        with self.assertRaisesRegex(ValueError, 'Missing required baseline types'):
            Matcher(baseline, metadata, Evidence())
        baseline['requiredTypes'] = []
        baseline['methods'][0]['params'] = ['System.Nullable<LLLLLLLLLLL>']
        with self.assertRaisesRegex(ValueError, 'Missing required baseline types'):
            Matcher(baseline, metadata, Evidence())

    def test_changed_required_getter_is_rejected(self):
        baseline, metadata = scoped_fixture()
        metadata['classes'][0]['methods'][-1]['code'] = 'different-origin'
        with self.assertRaisesRegex(ValueError, 'No verified type'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_shared_access_needs_unique_caller(self):
        baseline, metadata = scoped_fixture()
        other, required = metadata['classes'][0]['fields']
        other.update(role='changed', anchors=['shared'])
        required.update(role='changed', anchors=['shared', 'caller'])
        result = Matcher(baseline, metadata, Evidence()).solve()
        self.assertEqual(result['fields'][0]['target'], 'GGGGGGGGGGG')
        other['anchors'].append('caller')
        with self.assertRaisesRegex(ValueError, 'Ambiguous required field'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_conflicting_anchors_and_changed_write_role_stop(self):
        baseline, metadata = scoped_fixture()
        other, required = metadata['classes'][0]['fields']
        other.update(role='changed', anchors=['shared'])
        required.update(role='changed', anchors=['caller'])
        with self.assertRaisesRegex(ValueError, 'Ambiguous required field'):
            Matcher(baseline, metadata, Evidence()).solve()
        other['anchors'] = []
        baseline['fields'][0]['exactRole'] = True
        with self.assertRaisesRegex(ValueError, 'Ambiguous required field'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_duplicate_field_assignment_rejected(self):
        baseline, metadata = scoped_fixture()
        baseline['fields'].append(dict(baseline['fields'][0], name='SecondField'))
        with self.assertRaisesRegex(ValueError, 'Two logical fields'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_baseline_covers_source_identifiers(self):
        import re
        root = Path(__file__).resolve().parents[1]
        baseline = json.loads((root / 'update/baseline.json').read_bytes())
        source = '\n'.join(path.read_text('utf-8') for path in (root / 'src').iterdir()
                           if path.suffix in ('.cpp', '.inc', '.h') and path.name not in ('BindingCatalog.h', 'BindingMigration.h'))
        names = set(re.findall(r'"(<?[A-Z]{11}(?:>k__BackingField)?)"', source))
        covered = {item['logical'] for item in baseline['types']}
        covered.update(item['name'] for item in baseline['fields'] + baseline['methods'])
        self.assertFalse(names - covered)


class Migration(unittest.TestCase):
    def test_real_semantic_roles_after_names_order_offsets_change(self):
        baseline, metadata = fixture()
        result = Matcher(baseline, metadata, Evidence()).solve()
        self.assertEqual(result['fields'][0]['target'], 'GGGGGGGGGGG')
        self.assertEqual(result['fields'][0]['offset'], 32)
        self.assertEqual(result['methods'][0]['target'], 'IIIIIIIIIII')

    def test_bounded_addition(self):
        baseline, metadata = fixture()
        metadata['classes'][0]['fields'].append(dict(name='NewFeature', type='System.Boolean', flags=1, offset=40))
        self.assertEqual(Matcher(baseline, metadata, Evidence()).solve()['types'][0]['target'], 'FFFFFFFFFFF')

    def test_ambiguous_type_is_rejected(self):
        baseline, metadata = fixture()
        twin = copy.deepcopy(metadata['classes'][0])
        twin['name'] = 'KKKKKKKKKKK'
        metadata['classes'].append(twin)
        with self.assertRaisesRegex(ValueError, 'Ambiguous types'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_changed_semantic_getter_is_rejected(self):
        baseline, metadata = fixture()
        for m in metadata['classes'][0]['methods']:
            if m['code'] == 'origin': m['code'] = 'different-origin'
        with self.assertRaisesRegex(ValueError, 'No verified type'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_repeated_primitive_without_role_not_guessed(self):
        baseline, metadata = fixture()
        for c in baseline['types'] + metadata['classes']:
            for f in c['fields']: f['role'] = None
        with self.assertRaisesRegex(ValueError, 'Ambiguous required field'):
            Matcher(baseline, metadata, Evidence()).solve()

    def test_invalid_offset_and_retyped_field_rejected(self):
        for change in ({'offset': 1024}, {'type': 'System.Int32'}, {'flags': 17}):
            baseline, metadata = fixture()
            metadata['classes'][0]['fields'][1].update(change)
            with self.assertRaises(ValueError):
                Matcher(baseline, metadata, Evidence()).solve()

    def test_incomplete_metadata_rejected(self):
        baseline, metadata = fixture()
        metadata['complete'] = False
        with self.assertRaisesRegex(ValueError, 'Incomplete'):
            Matcher(baseline, metadata, Evidence())

    def test_common_enum_resolved_through_confirmed_owner_type(self):
        baseline, metadata = fixture()
        baseline['types'][0]['fields'][0]['type'] = 'LLLLLLLLLLL'
        baseline['types'][0]['shape'] = shape(baseline['types'][0])
        metadata['classes'][0]['fields'][1]['type'] = 'MMMMMMMMMMM'
        old_enum = dict(logical='LogicalEnum', name='LLLLLLLLLLL', image='Assembly-CSharp.dll',
                        parent='System.Enum', instanceSize=20, methods=[], fields=[
                            dict(name='value__', type='System.Int32', flags=6, offset=16),
                            dict(name='Enable', type='LLLLLLLLLLL', flags=32854, offset=0),
                            dict(name='Disable', type='LLLLLLLLLLL', flags=32854, offset=0)])
        old_enum['shape'] = shape(old_enum)
        baseline['types'].append(old_enum)
        for name in ('MMMMMMMMMMM', 'NNNNNNNNNNN'):
            new_enum = copy.deepcopy(old_enum)
            new_enum['name'] = name
            for f in new_enum['fields']:
                if f['type'] == old_enum['name']: f['type'] = name
            new_enum['_evidence'] = True
            metadata['classes'].append(new_enum)
        result = Matcher(baseline, metadata, Evidence()).solve()
        self.assertEqual(next(t for t in result['types'] if t['name'] == 'LogicalEnum')['target'], 'MMMMMMMMMMM')


if __name__ == '__main__':
    unittest.main()
