"""
Tests of tools/gather_conditionals.py, on small backups written here in the form JMRI saves them. Run by run_tests.py.
"""
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
import gather_conditionals as g     # noqa: E402

checks = failures = 0


def check(what, got, expected):
    global checks, failures
    checks += 1
    if got != expected:
        failures += 1
        print(f'FAILED  {what}\n    expected  {expected!r}\n    got       {got!r}')


def event(node, n):
    return f'{node}.{n >> 8:02X}.{n & 255:02X}'


def backup(folder, kind, node, name, conditionals, circuits=None):
    """A backup of a Tower LCC (rev-C7e1) or a Signal LCC-32H (rev-C1c). conditionals: {number from 1: {setting:
    value}}, settings named as in the backup after "Conditionals.Logic(n)."; the rest are the node's defaults.
    circuits: {number from 1: (description, link)}."""
    tower = kind == 'tower'
    lines = [('NODE ID' if tower else 'Node ID') + f'.Your name and description for this node.Node Name={name}']
    for n in range(32):
        p = f'Conditionals.Logic({n}).'
        base = 0x100 + n * 24
        s = {'Description': '', 'Function': 0}
        for v in (1, 2):
            s.update({f'Variable #{v}.Trigger': 0, f'Variable #{v}.Source': 0, f'Variable #{v}.Track Speed': 0,
                      f'Variable #{v}.set true': event(node, base + 4 * v - 4), f'Variable #{v}.set false': event(node, base + 4 * v - 3)})
        s.update({'Logic Operation': 0, 'Action.when true': 0, 'Action.when false': 4,
                  'Time Delay before action.Delay Time (1-60000)': 0, 'Time Delay before action.Units': 0,
                  'Time Delay before action.Retriggerable': 0})
        for a in range(4):
            s[f'Action({a}).Condition'] = 0
            if tower:
                s[f'Action({a}).Destination'] = 0
                s[f'Action({a}).Track Speed'] = 0
            s[f'Action({a}).Action Event'] = event(node, base + 8 + a)
        s.update(conditionals.get(n + 1, {}))
        lines += [f'{p}{k}={v}' for k, v in s.items()]
    for n in range(8 if tower else 31):
        description, link = (circuits or {}).get(n + 1, ('', g.BLANK))
        prefix = 'Track Receiver.Circuit' if tower else 'Track Circuits.Circuit'
        lines += [f'{prefix}({n}).{"Remote Mast" if tower else "Remote Signal"} Description={description}',
                  f'{prefix}({n}).Link Address={link}']
    if not tower:
        lines.append(f'Rule to Aspect.Signal Heads(0).Link Address={event(node, 0x168)}')
    path = os.path.join(folder, f'config.{node}-{name}-{"rev-C7e1" if tower else "rev-C1c"}-2026-12-13-15-51-18.txt')
    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    return path


def read(path):
    with open(path, encoding='utf-8') as f:
        return dict(line.rstrip('\n').split('=', 1) for line in f)


def run(folder, paths, chip=32):
    """Returns (restore file as a dict, the message if it stopped)."""
    out = os.path.join(folder, 'out')
    shutil.rmtree(out, ignore_errors=True)
    try:
        g.gather(paths, out, chip)
    except g.Stop as stop:
        return None, str(stop)
    return read(os.path.join(out, 'logic_node_restore.txt')), None


TOWER = '02.01.57.00.03.07'
SIGNAL = '02.01.57.11.00.14'
OTHER = '02.01.57.11.00.41'
C = 'Conditionals.Conditionals(%d).'
R = 'Track Circuits Received.Circuits(%d).'


def mast(stop_true, stop_false, circuit, red, yellow, green, last=3):
    """A Tower or 32H mast: Stop, Approach (next circuit at Stop), Clear (next circuit at Approach)."""
    return [
        {'Description': 'Stop', 'Function': 1, 'Logic Operation': 7, 'Variable #1.set true': stop_true,
         'Variable #1.set false': stop_false, 'Action(0).Condition': 1, 'Action(0).Action Event': red},
        {'Description': 'Approach', 'Function': 1, 'Logic Operation': 7, 'Variable #1.Source': circuit,
         'Action(0).Condition': 1, 'Action(0).Action Event': yellow},
        {'Description': 'Clear', 'Function': last, 'Logic Operation': 7, 'Variable #1.Source': circuit,
         'Variable #1.Track Speed': 5, 'Action.when false': 0,
         'Action(0).Condition': 3, 'Action(0).Action Event': green, 'Action(1).Condition': 4, 'Action(1).Action Event': yellow},
    ]


def test_tower_and_32h():
    with tempfile.TemporaryDirectory() as folder:
        link = event(SIGNAL, 0x4E8)
        tower = mast(event(TOWER, 0x66), event(TOWER, 0x67), 2, event(SIGNAL, 0x4B8), event(SIGNAL, 0x4BB), event(SIGNAL, 0x4BE))
        tower.insert(1, {'Function': 0, 'Description': 'blocked in the group'})
        signal = [
            {'Description': 'route', 'Function': 1, 'Logic Operation': 6, 'Action.when true': 2,
             'Action(0).Condition': 1, 'Action(0).Action Event': event(SIGNAL, 0x70)},
            {'Description': 'V2 only', 'Function': 1, 'Logic Operation': 8, 'Variable #1.Source': 9,
             'Variable #2.Source': 21, 'Variable #2.Track Speed': 7, 'Action.when true': 3},
            {'Description': 'trailing', 'Function': 1, 'Logic Operation': 1, 'Time Delay before action.Delay Time (1-60000)': 1500,
             'Time Delay before action.Units': 1, 'Time Delay before action.Retriggerable': 1,
             'Action(3).Condition': 6, 'Action(3).Action Event': event(OTHER, 0x3DB)},
        ]
        paths = [backup(folder, 'tower', TOWER, 'Island Turnouts', {i + 1: s for i, s in enumerate(tower)},
                        {2: ('L3R', link)}),
                 backup(folder, '32h', SIGNAL, 'North 32H', {i + 5: s for i, s in enumerate(signal)},
                        {9: ('unused', event(SIGNAL, 0x1A0)), 21: ('', link)})]
        restore, stopped = run(folder, paths)
        check('it converts', stopped, None)
        check('Tower Group', restore[C % 0 + 'Group Function'], '1')
        check('the blocked one is left out', restore[C % 1 + 'Description'], 'Approach')
        check('Tower Last (3) is Last here (2)', restore[C % 2 + 'Group Function'], '2')
        check('V1 Only (7) is 6 here', restore[C % 0 + 'Logic Function'], '6')
        check('Evaluate Next (4) is 3 here', restore[C % 0 + 'Action when False'], '3')
        check('Send then Exit Group', restore[C % 2 + 'Action when False'], '0')
        check('variable events', (restore[C % 0 + 'Variable 1.Event to set true'], restore[C % 0 + 'Variable 1.Event to set false']),
              (event(TOWER, 0x66), event(TOWER, 0x67)))
        check('track circuit 2 there is 1 here', (restore[C % 1 + 'Variable 1.Source'], restore[R % 0 + 'Link'],
                                                  restore[R % 0 + 'Description']), ('1', link, 'L3R'))
        check('track speed', restore[C % 2 + 'Variable 1.Track Speed'], '5')
        check('actions', [restore[C % 2 + f'Actions({a}).Send'] for a in range(4)], ['3', '4', '0', '0'])
        check('action event', restore[C % 2 + 'Actions(0).Event'], event(SIGNAL, 0x4BE))
        check('null (6) is 8 here', restore[C % 3 + 'Logic Function'], '8')
        check('Send then Evaluate Next (2) is 1 here', restore[C % 3 + 'Action when True'], '1')
        check('32H Group', restore[C % 3 + 'Group Function'], '1')
        check('V2 Only (8) is 7 here', restore[C % 4 + 'Logic Function'], '7')
        check('Exit Group (3) is 2 here', restore[C % 4 + 'Action when True'], '2')
        check('the same link is the same circuit', restore[C % 4 + 'Variable 2.Source'], '1')
        check('an ignored variable takes no circuit', (restore[C % 4 + 'Variable 1.Source'], restore[C % 4 + 'Variable 1.Event to set true'],
                                                       restore[R % 1 + 'Link']), ('0', g.BLANK, g.BLANK))
        check('a group without Last ends here', restore[C % 5 + 'Group Function'], '2')
        check('delay', [restore[C % 5 + 'Delay.' + k] for k in ('Time', 'Units', 'Retriggerable')], ['1500', '1', '1'])
        check('action 4', (restore[C % 5 + 'Actions(3).Send'], restore[C % 5 + 'Actions(3).Event']), ('6', event(OTHER, 0x3DB)))
        check('the rest are blocked', (restore[C % 6 + 'Group Function'], restore[C % 63 + 'Group Function']), ('0', '0'))
        check('only Group Function for the rest', C % 6 + 'Description' in restore, False)
        check('unused circuits are blank', (restore[R % 7 + 'Link'], restore[R % 7 + 'Description']), (g.BLANK, ''))
        names = g.setting_names()
        check('every setting is one of CDI.xml\'s', set(restore) <= set(names), True)
        check('in CDI.xml\'s order', list(restore), [n for n in names if n in restore])
        out = os.path.join(folder, 'out')
        check('block file for the Tower', read(os.path.join(out, f'block.{TOWER}.Island_Turnouts.txt')),
              {'Conditionals.Logic(0).Function': '0', 'Conditionals.Logic(2).Function': '0', 'Conditionals.Logic(3).Function': '0'})
        check('block file for the 32H', read(os.path.join(out, f'block.{SIGNAL}.North_32H.txt')),
              {f'Conditionals.Logic({n}).Function': '0' for n in (4, 5, 6)})
        with open(os.path.join(out, 'report.md'), encoding='utf-8') as f:
            text = f.read()
        check('the report notes the ignored circuit', 'Variable 1 watches track circuit 9, but V2 Only' in text, True)
        check('the report notes the group end', 'North 32H, conditional 7: its group had no Last' in text, True)
        check('the report lists an event nothing else uses', f'{event(OTHER, 0x3DB)}, sent by conditional 6 here (North 32H 7)' in text, True)


def test_stops():
    with tempfile.TemporaryDirectory() as folder:
        def one(kind, settings, circuits=None):
            return run(folder, [backup(folder, kind, TOWER if kind == 'tower' else SIGNAL, 'Node', {1: settings}, circuits)])[1]

        last = {'Function': 3}
        check('AND with Next', one('tower', dict(last, **{'Action.when false': 5})),
              'Node, conditional 1: Action when false is "AND with Next", which this node doesn\'t have')
        check('a track speed sent', 'action 2 sends a track speed' in one('tower', dict(last, **{'Action(1).Condition': 1, 'Action(1).Destination': 3})), True)
        check('a Destination with no action is fine', one('tower', dict(last, **{'Action(1).Destination': 3})), None)
        check('an unknown Function', one('tower', {'Function': 2}),
              'Node: Conditionals.Logic(0).Function is 2, which this tool doesn\'t know as a Function')
        check('a 32H Last is 2', one('32h', {'Function': 2}), None)
        check('a circuit with no link', one('tower', {'Function': 3, 'Variable #1.Source': 4}), None)
        check('a source the node doesn\'t have', 'Source is 9' in one('tower', {'Function': 3, 'Variable #1.Source': 9}), True)

        path = backup(folder, 'tower', TOWER, 'Node', {1: last})
        renamed = path.replace('rev-C7e1', 'rev-C7c')
        os.replace(path, renamed)
        check('an unknown version', 'software rev-C7c' in run(folder, [renamed])[1], True)
        os.remove(renamed)

        towers = many_towers(folder, 3)
        check('too many', run(folder, towers)[1].startswith('they don\'t fit: 96 conditionals, and this node has 64; '
                                                            '24 track circuits to receive, and this node has 8'), True)
        check('nothing to restore', os.path.exists(os.path.join(folder, 'out', 'logic_node_restore.txt')), False)
        check('one fits', run(folder, towers[:1])[1], None)
        check('two have too many circuits', run(folder, towers[:2])[1],
              f'they don\'t fit: 16 track circuits to receive, and this node has 8. See {os.path.join(folder, "out", "report.md")}. '
              'They fit a Logic node with a 64 KB chip: run this again with --chip 64.')
        with open(os.path.join(folder, 'out', 'report.md'), encoding='utf-8') as f:
            check('the report says so too', 'run this again with --chip 64' in f.read(), True)

        other = os.path.join(folder, 'config.05.01.01.01.94.05-Roundhouse-14.1-2026-12-13-15-58-55.txt')
        with open(other, 'w', encoding='utf-8') as f:
            f.write('Node.Node ID.Node Name=Roundhouse\nseg4.Bay(0).Door Open (C+P)=05.01.01.01.94.05.00.02\n')
        check('another kind of node is only read', run(folder, [other, towers[0]])[1], None)
        check('a file given twice counts once', run(folder, [towers[0], towers[0]])[1], None)
        try:
            g.gather([towers[0]], os.path.join(folder, 'out'), also=towers)
            also = None
        except g.Stop as stop:
            also = str(stop)
        check('--also only reads', also, None)
        with open(os.path.join(folder, 'out', 'report.md'), encoding='utf-8') as f:
            check('--also: 32 converted', '32 of 64 conditionals' in f.read(), True)
        strange = os.path.join(folder, 'config.05.01.01.01.94.09-Strange-1.0-2026-12-13-15-58-55.txt')
        with open(strange, 'w', encoding='utf-8') as f:
            f.write('Conditionals.Logic(0).Function=1\n')
        check('conditionals of an unknown kind', 'isn\'t a Tower LCC or a Signal LCC-32H' in run(folder, [strange])[1], True)


def many_towers(folder, count):
    """Tower LCCs with 32 conditionals each, every one watching one of the node's 8 track circuits."""
    return [backup(folder, 'tower', f'02.01.57.00.03.{n:02X}', f'T{n}',
                   {i + 1: {'Function': 3, 'Logic Operation': 7, 'Variable #1.Source': i % 8 + 1} for i in range(32)},
                   {c + 1: ('', event(f'02.01.57.11.00.{n:02X}', 0x100 + 8 * c)) for c in range(8)})
            for n in range(1, count + 1)]


def test_64kb():
    with tempfile.TemporaryDirectory() as folder:
        towers = many_towers(folder, 5)
        restore, stopped = run(folder, towers[:4], chip=64)
        check('128 conditionals and 32 circuits fit 64 KB', stopped, None)
        check('circuit 1 is Source 1', (restore[C % 0 + 'Variable 1.Source'], restore[C % 0 + 'Variable 1.Number']), ('1', '0'))
        check('circuit 8 is Source 8', (restore[C % 31 + 'Variable 1.Source'], restore[C % 31 + 'Variable 1.Number']), ('8', '0'))
        check('circuit 9 is in Number', (restore[C % 32 + 'Variable 1.Source'], restore[C % 32 + 'Variable 1.Number']), ('36', '9'))
        check('circuit 32 is in Number', (restore[C % 127 + 'Variable 1.Source'], restore[C % 127 + 'Variable 1.Number']), ('36', '32'))
        check('its link', restore[R % 31 + 'Link'], event('02.01.57.11.00.04', 0x100 + 8 * 7))
        check('the rest are blank', (restore[R % 32 + 'Link'], restore[R % 63 + 'Link']), (g.BLANK, g.BLANK))
        names = g.setting_names(g.CDI_FOR[64])
        check('every setting is one of CDI_64KB.xml\'s', set(restore) <= set(names), True)
        check('in its order', list(restore), [n for n in names if n in restore])
        with open(os.path.join(folder, 'out', 'report.md'), encoding='utf-8') as f:
            check('the report', '128 of 128 conditionals and 32 of 64 received track circuits are used, on a Logic node '
                                'with a 64 KB chip' in f.read(), True)
        check('more than 128', run(folder, towers, chip=64)[1],
              f'they don\'t fit: 160 conditionals, and this node has 128. See {os.path.join(folder, "out", "report.md")}.')
        names32 = set(g.setting_names(g.CDI_FOR[32]))
        check('the 32 KB names are all in the 64 KB CDI', names32 <= set(names), True)


def test_names():
    """The names JMRI gives settings, on a CDI with every case."""
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, 'cdi.xml')
        with open(path, 'w', encoding='utf-8') as f:
            f.write('<cdi><identification/><acdi/>'
                    '<segment space="253"><name>A</name><group><name>G</name><int size="1"><name>x</name></int></group>'
                    '<group><string size="4"><name>y</name></string></group></segment>'
                    '<segment space="253"><group replication="2"><name>R</name><eventid><name>e</name></eventid>'
                    '<group replication="3"><name>S</name><int size="1"><name>z</name></int></group></group></segment></cdi>')
        check('names', g.setting_names(path), ['A.G.x', 'A.y', 'seg3.R(0).e'] + [f'seg3.R(0).S({i}).z' for i in range(3)]
              + ['seg3.R(1).e'] + [f'seg3.R(1).S({i}).z' for i in range(3)])


def main():
    test_tower_and_32h()
    test_64kb()
    test_stops()
    test_names()
    print(f'{checks} checks, {failures} failed.')
    return int(failures != 0)


if __name__ == '__main__':
    sys.exit(main())
