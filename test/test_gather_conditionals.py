"""
Tests of tools/gather_conditionals.py, on small backups written here in the form JMRI saves them. Run by run_tests.py.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, '..', 'tools')
sys.path.insert(0, TOOLS)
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


def backup(folder, kind, node, name, conditionals, circuits=None, heads=None, lamp_heads=None):
    """A backup of a Tower LCC (rev-C7e1) or a Signal LCC-32H (rev-C1c). conditionals: {number from 1: {setting:
    value}}, settings named as in the backup after "Conditionals.Logic(n)."; the rest are the node's defaults.
    circuits: {number from 1: (description, link)}. A 32H's heads and lamp heads: {number from 1: {setting: value}},
    named after "Rule to Aspect.Signal Heads(n)." and "Individual Lamp Control.Lamp Heads(n)."."""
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
        for h in range(32):
            lines += [f'{g.HEAD % h}{k}={v}' for k, v in dict(head_defaults(node, h), **(heads or {}).get(h + 1, {})).items()]
        for n in range(32):
            lines += [f'{g.LAMP_HEAD % n}{k}={v}' for k, v in dict(lamp_defaults(node, n), **(lamp_heads or {}).get(n + 1, {})).items()]
    path = os.path.join(folder, f'config.{node}-{name}-{"rev-C7e1" if tower else "rev-C1c"}-2026-12-13-15-51-18.txt')
    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    return path


def head_defaults(node, h):
    """A 32H's head as it comes: Disabled, with events of its own. Its track circuit is a multiple of eight."""
    base = 0x1000 + h * 64
    s = {'Signal Processing': 0, 'Position': h + 1, 'Signal Description': '', 'Link Address': event(node, base + 48),
         'Lamp Fade': 0, 'Lamp 1 Intensity (0-255)': 128, 'Lamp 2 Intensity (0-255)': 128, 'Lamp 3 Intensity (0-255)': 128}
    for r in range(16):
        s.update({f'Rule({r}).Rule Name': 0, f'Rule({r}).Track Speed': 0, f'Rule({r}).Set Aspect': event(node, base + r * 3),
                  f'Rule({r}).Aspect is Set': event(node, base + r * 3 + 1),
                  f'Rule({r}).Aspect Cleared': event(node, base + r * 3 + 2)})
        for i in range(3):
            s.update({f'Rule({r}).Appearance({i}).Lamp Phase (A-B) - Flash Rate': 0, f'Rule({r}).Appearance({i}).Effect': 0})
    return s


def lamp_defaults(node, n):
    s = {'Position': 0}
    for i in range(3):
        a = f'Appearance({i}).'
        s.update({a + 'Lamp Description': '', a + 'Lamp On': event(node, 0x2000 + n * 8 + i * 2),
                  a + 'Lamp Off': event(node, 0x2001 + n * 8 + i * 2), a + 'Lamp Fade': 0, a + 'Lamp Assignment': 0,
                  a + 'Lamp Phase (A-B) - Flash Rate': 4, a + 'Lamp Intensity (0-255)': 55})
    return s


def read(path):
    with open(path, encoding='utf-8') as f:
        return dict(line.rstrip('\n').split('=', 1) for line in f)


def run(folder, paths, chip=32, masts=''):
    """Returns (restore file as a dict, the message if it stopped)."""
    out = os.path.join(folder, 'out')
    shutil.rmtree(out, ignore_errors=True)
    try:
        g.gather(paths, out, chip, masts=masts)
    except g.Stop as stop:
        return None, str(stop)
    return read(os.path.join(out, 'signal_node_restore.txt' if masts else 'logic_node_restore.txt')), None


def report_text(folder):
    with open(os.path.join(folder, 'out', 'report.md'), encoding='utf-8') as f:
        return f.read()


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
        check('too many', run(folder, towers)[1].startswith('they don\'t fit: 96 conditionals, and this node has 64. '), True)
        check('nothing to restore', os.path.exists(os.path.join(folder, 'out', 'logic_node_restore.txt')), False)
        check('one fits', run(folder, towers[:1])[1], None)
        check('two fit: 64 conditionals, 16 track circuits', run(folder, towers[:2])[1], None)
        check('five of 8 have too many circuits', run(folder, many_towers(folder, 5, per=8, first=0x11))[1],
              f'they don\'t fit: 40 track circuits to receive, and this node has 32. See {os.path.join(folder, "out", "report.md")}. '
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


def many_towers(folder, count, per=32, first=1):
    """Tower LCCs with per conditionals each, every one watching one of the node's 8 track circuits."""
    return [backup(folder, 'tower', f'02.01.57.00.03.{n:02X}', f'T{n}',
                   {i + 1: {'Function': 3, 'Logic Operation': 7, 'Variable #1.Source': i % 8 + 1} for i in range(per)},
                   {c + 1: ('', event(f'02.01.57.11.00.{n:02X}', 0x100 + 8 * c)) for c in range(8)})
            for n in range(first, first + count)]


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


H = 'Rule to Aspect.Signal Heads(%d).'
LH = 'Individual Lamp Control.Lamp Heads(%d).'


def rules(names, speeds, phases=None):
    """Settings for a head's first rules: their Rule Names and Track Speeds, and the lamps' phases."""
    s = {}
    for r, (name, speed) in enumerate(zip(names, speeds)):
        s.update({f'Rule({r}).Rule Name': name, f'Rule({r}).Track Speed': speed})
        for i, phase in enumerate((phases or {}).get(r, ())):
            s[f'Rule({r}).Appearance({i}).Lamp Phase (A-B) - Flash Rate'] = phase
    return s


def test_masts():
    with tempfile.TemporaryDirectory() as folder:
        north_heads = {
            1: dict(rules((1, 22, 30), (0, 5, 7), {0: (0, 0, 1), 1: (0, 4, 0), 2: (1, 0, 0)}), **{
                'Signal Processing': 1, 'Position': 2, 'Signal Description': 'U4-R', 'Lamp Fade': 1,
                'Lamp 2 Intensity (0-255)': 200, 'Rule(0).Appearance(1).Effect': 1}),
            2: {'Signal Processing': 2, 'Position': 3},
            4: {'Signal Processing': 2},                                    # no Enabled head above it
            5: dict(rules((1,), (0,)), **{'Signal Processing': 1, 'Position': 2, 'Signal Description': 'L8-L'}),
        }
        north_lamps = {3: {'Position': 9, 'Appearance(1).Lamp Assignment': 1,
                           'Appearance(1).Lamp Description': 'Yard light by the shed', 'Appearance(1).Lamp Phase (A-B) - Flash Rate': 7}}
        stop_north = event(SIGNAL, 0x1000)                                  # head 1's Stop
        north = backup(folder, '32h', SIGNAL, 'North 32H',
                       {1: {'Description': 'stop', 'Function': 2, 'Logic Operation': 7, 'Action(0).Condition': 1,
                            'Action(0).Action Event': stop_north}}, heads=north_heads, lamp_heads=north_lamps)
        south = backup(folder, '32h', OTHER, 'South 32H', {}, heads={1: dict(rules((1,), (0,)), **{'Signal Processing': 1})})
        tower = backup(folder, 'tower', TOWER, 'Island Turnouts',
                       {1: {'Function': 3, 'Logic Operation': 7, 'Variable #1.Source': 1}},
                       {1: ('U4R', event(SIGNAL, 0x1030))})

        restore, stopped = run(folder, [north, south, tower], masts='only')
        check('masts only: it converts', stopped, None)
        check('no conditionals and no track circuits', [k for k in restore if k.startswith(('Conditionals.', 'Track '))], [])
        check('head 1 is the Enabled head', (restore[H % 0 + 'Signal Processing'], restore[H % 0 + 'Signal Description'],
                                             restore[H % 0 + 'Position'], restore[H % 0 + 'Line']), ('1', 'U4-R', '2', '1'))
        check('its settings', (restore[H % 0 + 'Lamp Fade'], restore[H % 0 + 'Lamp 2 Intensity (0-255)'],
                               restore[H % 0 + 'Link Address'], restore[H % 0 + 'Rule(1).Rule Name'],
                               restore[H % 0 + 'Rule(1).Track Speed'], restore[H % 0 + 'Rule(2).Aspect Cleared'],
                               restore[H % 0 + 'Rule(1).Appearance(1).Lamp Phase (A-B) - Flash Rate'],
                               restore[H % 0 + 'Rule(0).Appearance(1).Effect']),
              ('1', '200', event(SIGNAL, 0x1030), '22', '5', event(SIGNAL, 0x1008), '4', '1'))
        check('every rule, used or not', restore[H % 0 + 'Rule(15).Set Aspect'], event(SIGNAL, 0x1000 + 45))
        check('head 2 is linked to it', (restore[H % 1 + 'Signal Processing'], restore[H % 1 + 'Position']), ('2', '3'))
        check('a Disabled head and a lonely Linked one are left out', (restore[H % 2 + 'Signal Description'],
                                                                         restore[H % 2 + 'Link Address']), ('L8-L', event(SIGNAL, 0x1130)))
        check('the next 32H is on line 2', (restore[H % 3 + 'Signal Processing'], restore[H % 3 + 'Line'],
                                            restore[H % 3 + 'Link Address']), ('1', '2', event(OTHER, 0x1030)))
        check('the rest are Disabled', (restore[H % 4 + 'Signal Processing'], restore[H % 31 + 'Signal Processing']), ('0', '0'))
        check('only Signal Processing for the rest', H % 4 + 'Position' in restore, False)
        check('a lamp head with an individual lamp', (restore[LH % 0 + 'Position'], restore[LH % 0 + 'Line'],
                                                      restore[LH % 0 + 'Appearance(1).Lamp Assignment'],
                                                      restore[LH % 0 + 'Appearance(1).Lamp Phase (A-B) - Flash Rate'],
                                                      restore[LH % 0 + 'Appearance(1).Lamp On'],
                                                      restore[LH % 0 + 'Appearance(0).Lamp Assignment']),
              ('9', '1', '1', '7', event(SIGNAL, 0x2000 + 2 * 8 + 2), '0'))
        check('its description is cut to 15', restore[LH % 0 + 'Appearance(1).Lamp Description'], 'Yard light by t')
        check('the other lamp heads are not under individual control',
              [restore[LH % 1 + f'Appearance({i}).Lamp Assignment'] for i in range(3)], ['0', '0', '0'])
        check('two pixel strings', (restore['Lines.Lines(0).Function'], restore['Lines.Lines(1).Function'],
                                    restore['Lines.Lines(1).Description']), ('5', '5', 'South 32H'))
        check('the other lines are as they are', 'Lines.Lines(2).Function' in restore, False)
        names = g.setting_names()
        check('every setting is one of CDI.xml\'s', set(restore) <= set(names), True)
        check('in CDI.xml\'s order', list(restore), [n for n in names if n in restore])
        out = os.path.join(folder, 'out')
        check('the 32H\'s block file', read(os.path.join(out, f'block.{SIGNAL}.North_32H.txt')),
              {H % 0 + 'Signal Processing': '0', H % 1 + 'Signal Processing': '0', H % 4 + 'Signal Processing': '0',
               LH % 2 + 'Appearance(1).Lamp Assignment': '0'})
        check('none for the Tower', os.path.exists(os.path.join(out, f'block.{TOWER}.Island_Turnouts.txt')), False)
        text = report_text(folder)
        check('the report: what is used', '4 of 32 signal heads, in 3 masts, and 1 of 32 lamp heads are used, on 2 pixel '
                                          'strings.' in text, True)
        check('the report notes the lonely Linked head', 'North 32H, head 4: Linked to Previous, with no Enabled head' in text, True)
        check('the report notes the shared pixel', 'North 32H, heads 1 and 5: both on pixel 2' in text, True)
        check('the report notes the cut', 'Here it has 15: "Yard light by t"' in text, True)
        check('the report: the Tower is only read', '- Island Turnouts: no masts of a Signal LCC-32H' in text, True)
        check('the report: the lists', 'The node lists 7 consumed and 13 produced events' in text, True)
        check('a Set Aspect that nothing sends', f'{event(SIGNAL, 0x1003)}, head 1 here (U4-R), rule 2, Set Aspect' in text, True)
        check('but not one a conditional sends', f'{stop_north}, head 1 here' in text, False)
        check('a speed nothing watches', '- head 3 here (L8-L)' in text, True)
        check('but not one a Tower watches', '- head 1 here (U4-R)\n' in text, False)

        restore, stopped = run(folder, [north, tower], masts='with')
        check('masts with conditionals: it converts', stopped, None)
        check('the conditionals', (restore[C % 0 + 'Description'], restore[C % 1 + 'Group Function'], restore[R % 0 + 'Link']),
              ('stop', '2', event(SIGNAL, 0x1030)))
        check('and the masts', (restore[H % 0 + 'Signal Description'], restore[H % 2 + 'Signal Processing']), ('U4-R', '1'))
        check('the block file has both', read(os.path.join(out, f'block.{SIGNAL}.North_32H.txt')),
              {'Conditionals.Logic(0).Function': '0', H % 0 + 'Signal Processing': '0', H % 1 + 'Signal Processing': '0',
               H % 4 + 'Signal Processing': '0', LH % 2 + 'Appearance(1).Lamp Assignment': '0'})
        text = report_text(folder)
        check('a mast\'s Set Aspect that a moved conditional sends is not lonely', f'- {stop_north}' in text, False)
        check('the lists, with the conditional\'s', 'The node lists 8 consumed and 11 produced events' in text, True)
        restore, stopped = run(folder, [north, tower])
        check('without --masts, no masts', [k for k in restore if k.startswith(('Rule to', 'Individual', 'Lines'))], [])


def test_mast_limits():
    with tempfile.TemporaryDirectory() as folder:
        big = {h + 1: dict(rules((1, 2, 3, 4), (0, 2, 4, 7)), **{'Signal Processing': 1}) for h in range(29)}
        path = backup(folder, '32h', SIGNAL, 'North 32H', {}, heads=big)
        try:
            _, warnings = g.gather([path], os.path.join(folder, 'out'), masts='only')
        except g.Stop as stop:
            warnings = str(stop)
        check('29 masts of four rules: six too many', warnings,
              [f'6 produced events don\'t fit the node\'s list of 255: see {os.path.join(folder, "out", "report.md")}'])
        text = report_text(folder)
        check('the speeds are listed', 'track speed\n' in text.split('don\'t fit')[1], False)
        check('the last six Aspect Cleared are not', text.count(', Aspect Cleared\n'), 6)
        check('the last of them', f'- {event(SIGNAL, 0x1000 + 28 * 64 + 11)}, head 29 here (), rule 4, Aspect Cleared' in text, True)

        many = [backup(folder, '32h', f'02.01.57.11.01.{n:02X}', f'S{n}', {}, heads={1: {'Signal Processing': 1}})
                for n in range(5)]
        check('five strings', run(folder, many, masts='only')[1].startswith(
            'they don\'t fit: the masts of 5 Signal LCC-32H nodes, each on a pixel string of its own, and this node drives 4'), True)
        check('four fit', run(folder, many[:4], masts='only')[1], None)
        twenty = {h + 1: {'Signal Processing': 1 if h % 2 == 0 else 2} for h in range(20)}
        two = [backup(folder, '32h', f'02.01.57.11.02.{n:02X}', f'T{n}', {}, heads=twenty) for n in range(2)]
        check('too many heads', run(folder, two, masts='only')[1].startswith(
            'they don\'t fit: 40 signal heads in masts, and this node has 32'), True)
        check('the report says what each needs', '| T0 | 20 | 0 |' in report_text(folder), True)
        bad = backup(folder, '32h', SIGNAL, 'Bad', {}, heads={1: {'Signal Processing': 1, 'Rule(0).Track Speed': 9}})
        check('a value this node doesn\'t take', run(folder, [bad], masts='only')[1],
              f'Bad: {H % 0}Rule(0).Track Speed is 9, which this tool doesn\'t know as a Track Speed')
        none = backup(folder, '32h', SIGNAL, 'Dark', {})
        check('a 32H with no masts', run(folder, [none], masts='only')[1], None)
        check('says so', '- Dark: it has no masts and no lamps under individual control' in report_text(folder), True)


def test_masts_of():
    with tempfile.TemporaryDirectory() as folder:
        def sends(*events, function=2, description=''):
            s = {'Function': function, 'Logic Operation': 7, 'Description': description}
            for a, e in enumerate(events):
                s.update({f'Action({a}).Condition': 1, f'Action({a}).Action Event': e})
            return s
        n_stop, n_clear = event(SIGNAL, 0x1000), event(SIGNAL, 0x1006)        # North head 1, rules 1 and 3
        s_stop = event(OTHER, 0x1000)                                          # South head 1, rule 1
        lamp_on = event(SIGNAL, 0x2000)                                        # North lamp head 1, lamp 1
        north = backup(folder, '32h', SIGNAL, 'North 32H', {1: sends(n_clear, description='own')},
                       heads={1: dict(rules((1, 22, 30), (0, 5, 7)), **{'Signal Processing': 1})},
                       lamp_heads={1: {'Appearance(0).Lamp Assignment': 1}})
        south = backup(folder, '32h', OTHER, 'South 32H',
                       {1: sends(s_stop, description='south'), 2: sends(n_stop, description='for north')},
                       heads={1: dict(rules((1,), (0,)), **{'Signal Processing': 1})})
        tower = backup(folder, 'tower', TOWER, 'Island Turnouts', {
            1: sends(function=1, description='A'), 2: sends(n_stop, function=3),             # a group of two
            3: sends(s_stop, function=3, description='B'),
            4: sends(event(TOWER, 0x50), function=3, description='C'),
            5: sends(n_stop, s_stop, function=3, description='D'),
            6: sends(lamp_on, function=3, description='E'),
            7: {'Function': 0}, 8: sends(n_clear, function=1, description='F'),           # a group without Last
        })
        blocked = backup(folder, 'tower', '02.01.57.00.03.08', 'Quiet', {})
        out = os.path.join(folder, 'out')
        shutil.rmtree(out, ignore_errors=True)
        g.gather([tower, south, blocked], out, masts_of=[north])
        restore = read(os.path.join(out, 'signal_node_restore.txt'))
        check('--masts-of: the groups that set its masts', [restore[C % i + 'Description'] for i in range(6)],
              ['A', '', 'E', 'F', 'for north', 'own'])
        check('a group keeps its Group', (restore[C % 0 + 'Group Function'], restore[C % 1 + 'Group Function']), ('1', '2'))
        check('the last group gets its Last', restore[C % 3 + 'Group Function'], '2')
        check('the rest are blocked', restore[C % 6 + 'Group Function'], '0')
        check('only that 32H\'s masts', (restore[H % 0 + 'Link Address'], restore[H % 1 + 'Signal Processing'],
                                         restore['Lines.Lines(0).Description']), (event(SIGNAL, 0x1030), '0', 'North 32H'))
        check('the Tower\'s block file', read(os.path.join(out, f'block.{TOWER}.Island_Turnouts.txt')),
              {f'Conditionals.Logic({n}).Function': '0' for n in (0, 1, 5, 7)})
        check('the other 32H\'s: its conditional, not its masts', read(os.path.join(out, f'block.{OTHER}.South_32H.txt')),
              {'Conditionals.Logic(1).Function': '0'})
        check('the 32H\'s own: both', read(os.path.join(out, f'block.{SIGNAL}.North_32H.txt')),
              {'Conditionals.Logic(0).Function': '0', H % 0 + 'Signal Processing': '0', LH % 0 + 'Appearance(0).Lamp Assignment': '0'})
        text = report_text(folder)
        check('the report names the masts', 'The conditionals are the groups that set the masts and lamps of North 32H.' in text, True)
        check('another 32H\'s masts', '| Island Turnouts | 3 | B | it sets masts on South 32H |' in text, True)
        check('no masts', '| Island Turnouts | 4 | C | it sets none of these masts |' in text, True)
        check('both', '| Island Turnouts | 5 | D | it sets masts here and on South 32H |' in text, True)
        check('the other 32H\'s own', '| South 32H | 1 | south | it sets masts on South 32H |' in text, True)
        check('a node with all blocked', '- Quiet: all its conditionals are blocked' in text, True)
        try:
            g.gather([north], out, masts_of=[tower])
            stopped = None
        except g.Stop as stop:
            stopped = str(stop)
        check('--masts-of takes only 32Hs', stopped is not None and stopped.endswith('--masts-of takes backups of Signal LCC-32H nodes'), True)


def test_blank_unused():
    with tempfile.TemporaryDirectory() as folder:
        def at(n):
            return event(SIGNAL, 0x1000 + n)
        # North head 1, rules 1-3: Set Aspect at 0, 3, 6; Aspect is Set at 1, 4, 7; Aspect Cleared at 2, 5, 8.
        # Head 2's Set Aspect is head 1 rule 3's Aspect is Set.
        north = backup(folder, '32h', SIGNAL, 'North 32H',
                       {1: {'Function': 2, 'Logic Operation': 7, 'Variable #1.set true': at(5),
                            'Action(0).Condition': 1, 'Action(0).Action Event': at(0)}},
                       heads={1: dict(rules((1, 22, 30), (0, 5, 7)), **{'Signal Processing': 1, 'Signal Description': 'N1'}),
                              2: dict(rules((1,), (0,)), **{'Signal Processing': 1, 'Rule(0).Set Aspect': at(7)})})
        tower = backup(folder, 'tower', TOWER, 'Island Turnouts',
                       {1: {'Function': 3, 'Logic Operation': 7, 'Variable #1.set true': at(2)}})
        out = os.path.join(folder, 'out')
        shutil.rmtree(out, ignore_errors=True)
        g.gather([tower], out, masts_of=[north], blank=['cleared'])
        restore = read(os.path.join(out, 'signal_node_restore.txt'))
        cleared = [restore[H % 0 + f'Rule({r}).Aspect Cleared'] for r in range(4)] + [restore[H % 1 + 'Rule(0).Aspect Cleared']]
        check('--blank-unused cleared: what nothing uses', cleared, [at(2), at(5), g.BLANK, at(11), g.BLANK])
        check('Aspect is Set kept', restore[H % 0 + 'Rule(0).Aspect is Set'], at(1))
        text = report_text(folder)
        check('the report says how many', 'Left blank, as nothing else uses them, so that the node neither sends nor lists '
              'them: 2 Aspect Cleared events.' in text, True)
        check('another node uses it', f'- Head 1 here (N1), rule 1: its Aspect Cleared {at(2)} is kept, as Island Turnouts: '
              'Conditionals.Logic(0).Variable #1.set true uses it.' in text, True)
        check('a conditional here uses it', f'- Head 1 here (N1), rule 2: its Aspect Cleared {at(5)} is kept, as conditional 1 '
              'here uses it.' in text, True)
        g.gather([tower], out, masts_of=[north], blank=['cleared', 'set'])
        restore = read(os.path.join(out, 'signal_node_restore.txt'))
        check('--blank-unused cleared set', [restore[H % 0 + f'Rule({r}).Aspect is Set'] for r in range(3)]
              + [restore[H % 1 + 'Rule(0).Aspect is Set']], [g.BLANK, g.BLANK, at(7), g.BLANK])
        text = report_text(folder)
        check('both counted', 'them: 3 Aspect is Set and 2 Aspect Cleared events.' in text, True)
        check('a mast here acts on it', f'- Head 1 here (N1), rule 3: its Aspect is Set {at(7)} is kept, as head 2 here, '
              'rule 1 uses it.' in text, True)
        result = subprocess.run([sys.executable, os.path.join(TOOLS, 'gather_conditionals.py'), tower,
                                 '--blank-unused', 'cleared', '-o', out], capture_output=True, text=True)
        check('--blank-unused needs masts', (result.returncode, '--blank-unused needs --masts' in result.stderr), (2, True))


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
    test_masts()
    test_mast_limits()
    test_masts_of()
    test_blank_unused()
    test_names()
    print(f'{checks} checks, {failures} failed.')
    return int(failures != 0)


if __name__ == '__main__':
    sys.exit(main())
