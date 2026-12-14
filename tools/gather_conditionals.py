"""
gather_conditionals.py -- gathers the conditionals of RR-CirKits nodes into one file to restore onto this node.

    py -3 tools/gather_conditionals.py BACKUP... [--also BACKUP...] [--chip 64] [-o FOLDER]

Each BACKUP is a file saved with "Backup..." in a node's configuration window in JMRI. The nodes it converts:

    Tower LCC        software rev-C7e1
    Signal LCC-32H   software rev-C1c

--chip 64 is for a Logic node built for a 64 KB settings chip: 128 conditionals and 64 received track circuits,
rather than 64 and 8. Backups of other nodes, and those after --also, are only read: the report says which nodes use the events that
the moved conditionals send and watch. A file given twice counts once. It writes, in FOLDER (by default "converted", next to the first backup):

    logic_node_restore.txt   restore it onto this node with "Restore..." in JMRI, then press "Save Changes".
                             It replaces every conditional and every received track circuit on the node
    block.<node>.txt         one for each node that had conditionals: restore it onto that node to block the
                             conditionals that moved. Restoring the node's own backup undoes it
    report.md                what went where, and what to check

Settings are translated by what they mean, not copied as numbers: the three kinds of node number some choices
differently. What this node can't do the same way stops the conversion with a message, and nothing is written:
"AND with Next" and "OR with Next", an action that sends a track speed, a value this tool doesn't know, and more
conditionals or track circuits than this node has (both are read from CDI.xml, or CDI_64KB.xml with --chip 64).
Track circuits 1 to 8 here are watched with Sources 1 to 8, as on a Tower LCC; the rest with "The track circuit in
Number".

The settings' names in the restore file are made from CDI.xml the way JMRI makes them. That was checked against
JMRI backups of three other nodes of this family, whose CDI.xml files were at hand.
"""
import argparse
import os
import re
import sys
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
CDI = os.path.join(HERE, '..', 'CDI.xml')
CDI_FOR = {32: CDI, 64: os.path.join(HERE, '..', 'CDI_64KB.xml')}     # by the settings chip's size in KB
BLANK = '00.00.00.00.00.00.00.00'
EVENT = re.compile(r'^[0-9A-Fa-f]{2}(\.[0-9A-Fa-f]{2}){7}$')

# This node's codes (logic_engine.h, and logic_node_spec.md 4.1).
GROUP, LAST, BLOCKED = 1, 2, 0
CIRCUIT_SOURCES = 8                 # Sources 1 to 8 are track circuits 1 to 8
CIRCUIT_IN_NUMBER = 36              # the Source for any track circuit: the one in Number
V1_ONLY, V2_ONLY, NULL = 6, 7, 8

# What each kind of node calls its settings, and how its numbers translate to this node's. Taken from the CDI
# inside each node's firmware: TowerLCC_C7e1_UPDATE.hex and SignalLCC_32H_C1c_UPDATE.hex.
KINDS = {
    'Tower LCC': {
        'versions': ('rev-C7e1',),
        'circuits': ('Track Receiver.Circuit(%d).', 'Remote Mast Description', 8),
        'function': {0: BLOCKED, 1: GROUP, 3: LAST},
    },
    'Signal LCC-32H': {
        'versions': ('rev-C1c',),
        'circuits': ('Track Circuits.Circuit(%d).', 'Remote Signal Description', 31),
        'function': {0: BLOCKED, 1: GROUP, 2: LAST},
    },
}
# The same on both kinds.
LOGIC_OPERATION = {0: 0, 1: 1, 2: 2, 3: 3, 4: 4, 5: 5, 6: NULL, 7: V1_ONLY, 8: V2_ONLY}
LOGIC_OPERATION_NAMES = {V1_ONLY: 'V1 Only', V2_ONLY: 'V2 Only', NULL: 'null => true'}     # this node's codes
ACTION_WHEN = {0: 0, 2: 1, 3: 2, 4: 3}         # Send then Exit Group, Send then Evaluate Next, Exit Group, Evaluate Next
ACTION_WHEN_MISSING = {5: 'AND with Next', 6: 'OR with Next'}
CONDITIONALS = 32


class Stop(Exception):
    """A backup that can't be converted. Nothing is written."""


def setting_names(cdi_path=CDI):
    """Every setting's name as JMRI writes it in a backup: segment, then groups, then the setting, with (n) after a
    replicated group, counted from 0. A segment without a name is "seg" and its place among <cdi>'s elements."""
    root = ET.parse(cdi_path).getroot()
    names = []

    def name_of(element):
        name = element.find('name')
        return name.text.strip() if name is not None and name.text else ''

    def walk(element, prefix):
        for child in element:
            if child.tag == 'group':
                name = name_of(child)
                if 'replication' in child.attrib:
                    for i in range(int(child.get('replication'))):
                        walk(child, prefix + f'{name}({i}).')
                else:
                    walk(child, prefix + (name + '.' if name else ''))
            elif child.tag in ('int', 'string', 'eventid', 'float'):
                names.append(prefix + name_of(child))

    for i, segment in enumerate(root):
        if segment.tag == 'segment':
            walk(segment, (name_of(segment) or f'seg{i}') + '.')
    return names


class Target:
    """This node, as its CDI lays it out: CDI.xml for a 32 KB chip, CDI_64KB.xml for a 64 KB one."""

    def __init__(self, chip=32):
        self.chip = chip
        self.cdi = os.path.basename(CDI_FOR[chip])
        self.names = setting_names(CDI_FOR[chip])
        known = set(self.names)
        self.conditionals = sum(1 for n in self.names if re.fullmatch(r'Conditionals\.Conditionals\(\d+\)\.Group Function', n))
        self.circuits = sum(1 for n in self.names if re.fullmatch(r'Track Circuits Received\.Circuits\(\d+\)\.Link', n))
        for n in (self.conditional(0, 'Group Function'), self.conditional(0, 'Actions(3).Event'), self.circuit(0, 'Link')):
            if n not in known:
                raise Stop(f'{self.cdi} has no setting "{n}": this tool needs updating')

    @staticmethod
    def conditional(i, name):
        return f'Conditionals.Conditionals({i}).{name}'

    @staticmethod
    def circuit(i, name):
        return f'Track Circuits Received.Circuits({i}).{name}'


class Backup:
    """One node's JMRI backup."""

    def __init__(self, path):
        self.path = path
        self.file = os.path.basename(path)
        self.values = {}
        with open(path, encoding='utf-8-sig') as f:
            for line in f:
                line = line.rstrip('\r\n')
                if '=' in line:
                    key, value = line.split('=', 1)
                    self.values[key] = value
        match = re.match(r'config\.((?:[0-9A-Fa-f]{2}\.){5}[0-9A-Fa-f]{2})', self.file)
        self.node_id = match.group(1).upper() if match else '?'
        self.name = next((v for k, v in self.values.items() if k.endswith('.Node Name') and v.strip()), self.file)
        version = re.search(r'-(rev-[^-]+)-\d{4}-\d\d-\d\d-', self.file)
        self.version = version.group(1) if version else None
        self.kind = None
        if 'Track Receiver.Circuit(0).Link Address' in self.values and 'Conditionals.Logic(0).Action(0).Destination' in self.values:
            self.kind = 'Tower LCC'
        elif 'Track Circuits.Circuit(0).Link Address' in self.values and 'Rule to Aspect.Signal Heads(0).Link Address' in self.values:
            self.kind = 'Signal LCC-32H'

    def has_conditionals(self):
        return 'Conditionals.Logic(0).Function' in self.values

    def get(self, key):
        if key not in self.values:
            raise Stop(f'{self.file}: no setting "{key}"')
        return self.values[key]

    def number(self, key, choices, what):
        text = self.get(key)
        try:
            value = int(text)
        except ValueError:
            raise Stop(f'{self.name}: {key} is "{text}", not a number')
        if value not in choices:
            raise Stop(f'{self.name}: {key} is {value}, which this tool doesn\'t know as {what}')
        return value

    def event(self, key):
        text = self.get(key).strip()
        if not EVENT.match(text):
            raise Stop(f'{self.name}: {key} is "{text}", not an event ID')
        return text.upper()


def uses(operation):
    """Which variables a logic function looks at (this node's codes)."""
    if operation == V1_ONLY:
        return (True, False)
    if operation == V2_ONLY:
        return (False, True)
    if operation == NULL:
        return (False, False)
    return (True, True)


class Gathering:
    def __init__(self, target):
        self.target = target
        self.conditionals = []      # (backup, its number counted from 1, {this node's setting: value})
        self.circuits = {}          # link -> (description, [(backup, its circuit number)])
        self.notes = []
        self.moved = {}             # backup -> [its numbers counted from 1]

    def circuit_for(self, backup, number, prefix, describe):
        link = backup.event(prefix % (number - 1) + 'Link Address')
        if link == BLANK:
            return None
        if link not in self.circuits:
            description = backup.get(prefix % (number - 1) + describe).strip() or f'{backup.name[:12]} {number}'
            self.circuits[link] = (description, [])
        self.circuits[link][1].append((backup, number))
        return list(self.circuits).index(link) + 1

    def add(self, backup):
        kind = KINDS[backup.kind]
        prefix, describe, circuits = kind['circuits']
        moved = []
        for n in range(CONDITIONALS):
            p = f'Conditionals.Logic({n}).'
            function = kind['function'][backup.number(p + 'Function', kind['function'], 'a Function')]
            if function == BLOCKED:
                continue
            here = f'{backup.name}, conditional {n + 1}'
            operation = LOGIC_OPERATION[backup.number(p + 'Logic Operation', LOGIC_OPERATION, 'a Logic Operation')]
            s = {'Description': backup.get(p + 'Description'), 'Group Function': function, 'Logic Function': operation}
            for which, used in zip((1, 2), uses(operation)):
                v = p + f'Variable #{which}.'
                mine = f'Variable {which}.'
                s[mine + 'Trigger'] = backup.number(v + 'Trigger', (0, 1, 2), 'a Trigger')
                s[mine + 'Track Speed'] = backup.number(v + 'Track Speed', range(8), 'a Track Speed')
                s[mine + 'Number'] = 0
                source = backup.number(v + 'Source', range(circuits + 1), 'a Source')
                true_event, false_event = backup.event(v + 'set true'), backup.event(v + 'set false')
                if source and not used:
                    self.notes.append(f'{here}: Variable {which} watches track circuit {source}, but '
                                      f'{LOGIC_OPERATION_NAMES.get(operation, "its Logic Operation")} doesn\'t look at it. '
                                      'It is left with no events here, so that it takes no track circuit.')
                    source, true_event, false_event = 0, BLANK, BLANK
                elif source:
                    slot = self.circuit_for(backup, source, prefix, describe)
                    if slot is None:
                        self.notes.append(f'{here}: Variable {which} watches track circuit {source}, which has no Link '
                                          'Address, so it is never true. It is left with no events here.')
                        source, true_event, false_event = 0, BLANK, BLANK
                    elif slot <= CIRCUIT_SOURCES:
                        source = slot
                    else:
                        source = CIRCUIT_IN_NUMBER
                        s[mine + 'Number'] = slot
                s[mine + 'Source'] = source
                s[mine + 'Event to set true'] = true_event
                s[mine + 'Event to set false'] = false_event
            for when in ('true', 'false'):
                key = p + f'Action.when {when}'
                code = backup.number(key, list(ACTION_WHEN) + list(ACTION_WHEN_MISSING), f'an Action when {when}')
                if code in ACTION_WHEN_MISSING:
                    raise Stop(f'{here}: Action when {when} is "{ACTION_WHEN_MISSING[code]}", which this node doesn\'t have')
                s[f'Action when {when.capitalize()}'] = ACTION_WHEN[code]
            d = p + 'Time Delay before action.'
            s['Delay.Time'] = backup.number(d + 'Delay Time (1-60000)', range(60001), 'a Delay Time')
            s['Delay.Units'] = backup.number(d + 'Units', (0, 1, 2), 'Units')
            s['Delay.Retriggerable'] = backup.number(d + 'Retriggerable', (0, 1), 'Retriggerable')
            for a in range(4):
                q = p + f'Action({a}).'
                send = backup.number(q + 'Condition', range(7), 'an action Condition')
                if send and backup.kind == 'Tower LCC' and backup.number(q + 'Destination', range(9), 'a Destination'):
                    raise Stop(f'{here}: action {a + 1} sends a track speed (its Destination is a track circuit). '
                               'Here a conditional sends a track circuit\'s event instead; this tool can\'t do that yet')
                s[f'Actions({a}).Send'] = send
                s[f'Actions({a}).Event'] = backup.event(q + 'Action Event')
            self.conditionals.append((backup, n + 1, s))
            moved.append(n + 1)
        if moved and self.conditionals[-1][2]['Group Function'] == GROUP:
            last = self.conditionals[-1]
            last[2]['Group Function'] = LAST
            self.notes.append(f'{backup.name}, conditional {last[1]}: its group had no Last (Single), so it ended at the '
                              'end of the table. It is Last (Single) here, so that the next node\'s conditionals '
                              'don\'t join its group.')
        if moved:
            self.moved[backup] = moved

    def check(self, target=None):
        target = target or self.target
        problems = []
        if len(self.conditionals) > target.conditionals:
            problems.append(f'{len(self.conditionals)} conditionals, and this node has {target.conditionals}')
        if len(self.circuits) > target.circuits:
            problems.append(f'{len(self.circuits)} track circuits to receive, and this node has {target.circuits}')
        return problems

    def bigger_chip(self):
        """What to say when they don't fit, but would on a 64 KB chip."""
        if self.target.chip == 32 and not self.check(Target(64)):
            return 'They fit a Logic node with a 64 KB chip: run this again with --chip 64.'
        return ''

    def restore_lines(self):
        """The restore file, in the CDI's order. Every conditional and every received circuit is written."""
        values = {}
        for i, (_, _, s) in enumerate(self.conditionals):
            for name, value in s.items():
                values[self.target.conditional(i, name)] = value
        for i in range(len(self.conditionals), self.target.conditionals):
            values[self.target.conditional(i, 'Group Function')] = BLOCKED
        links = list(self.circuits.items())
        for i in range(self.target.circuits):
            description, link = (links[i][1][0][:16], links[i][0]) if i < len(links) else ('', BLANK)
            values[self.target.circuit(i, 'Description')] = description
            values[self.target.circuit(i, 'Link')] = link
        unknown = set(values) - set(self.target.names)
        if unknown:
            raise Stop(f'not in {self.target.cdi}: ' + ', '.join(sorted(unknown)))
        return [f'{name}={values[name]}' for name in self.target.names if name in values]

    @staticmethod
    def block_lines(moved):
        return [f'Conditionals.Logic({n - 1}).Function=0' for n in moved]


def where_used(backups, skip):
    """Every event ID in the backups, with where it appears. skip: keys of conditionals that move."""
    found = {}
    for backup in backups:
        for key, value in backup.values.items():
            value = value.strip().upper()
            if EVENT.match(value) and value != BLANK and (backup, key.split('.Variable')[0].split('.Action')[0]) not in skip:
                found.setdefault(value, []).append(f'{backup.name}: {key}')
    return found


def report(gathering, backups, skipped, problems):
    out = ['# Conditionals gathered for the Logic node', '']
    if problems:
        out += ['**They don\'t fit:** ' + '; '.join(problems) + '. Nothing to restore was written. '
                + gathering.bigger_chip(), '',
                'What each node needs:', '', '| Node | Conditionals | Track circuits watched |', '|---|---|---|']
        for backup, moved in gathering.moved.items():
            links = {link for link, (_, users) in gathering.circuits.items() if any(b is backup for b, _ in users)}
            out.append(f'| {backup.name} | {len(moved)} | {len(links)} |')
        out.append('')
    else:
        out += [f'{len(gathering.conditionals)} of {gathering.target.conditionals} conditionals and '
                f'{len(gathering.circuits)} of {gathering.target.circuits} received track circuits are used, on a Logic '
                f'node with a {gathering.target.chip} KB chip.', '']
    out += ['## Conditionals', '', '| Here | From | Its number | Description |', '|---|---|---|---|']
    for i, (backup, n, s) in enumerate(gathering.conditionals):
        out.append(f'| {i + 1} | {backup.name} | {n} | {s["Description"]} |')
    out += ['', '## Track circuits received', '', '| Here | Link | Description | Was |', '|---|---|---|---|']
    for i, (link, (description, users)) in enumerate(gathering.circuits.items()):
        was = ', '.join(f'{b.name} {n}' for b, n in dict.fromkeys(users))
        out.append(f'| {i + 1} | {link} | {description[:16]} | {was} |')
    if gathering.notes:
        out += ['', '## Notes', ''] + ['- ' + note for note in gathering.notes]
    skip = {(b, f'Conditionals.Logic({n - 1})') for b, moved in gathering.moved.items() for n in moved}
    found = where_used(backups, skip)
    sent, watched = {}, {}
    def by(numbers):
        return ', '.join(f'conditional {i} here ({gathering.conditionals[i - 1][0].name} {gathering.conditionals[i - 1][1]})'
                         for i in numbers)
    for i, (_, _, s) in enumerate(gathering.conditionals):
        for a in range(4):
            if s[f'Actions({a}).Send'] and s[f'Actions({a}).Event'] != BLANK:
                sent.setdefault(s[f'Actions({a}).Event'], []).append(i + 1)
        for which, used in zip((1, 2), uses(s['Logic Function'])):
            if used and s[f'Variable {which}.Source'] == 0:
                for e in ('true', 'false'):
                    event = s[f'Variable {which}.Event to set {e}']
                    if event != BLANK:
                        watched.setdefault(event, []).append(i + 1)
    lonely_sent = [e for e in sent if e not in found and e not in watched]
    lonely_watched = [e for e in watched if e not in found and e not in sent]
    out += ['', '## Events to check', '',
            'Events that the moved conditionals send and no other setting in these backups uses. Something not '
            'backed up here, such as JMRI, may use them:', '']
    out += [f'- {e}, sent by {by(sent[e])}' for e in lonely_sent] or ['- none']
    out += ['', 'Events that the moved conditionals watch and no other setting in these backups uses. Something '
            'not backed up here, such as JMRI, may send them:', '']
    out += [f'- {e}, watched by {by(watched[e])}' for e in lonely_watched] or ['- none']
    if skipped:
        out += ['', '## Backups with no conditionals read', ''] + [f'- {name}: {why}' for name, why in skipped]
    return '\n'.join(out) + '\n'


def gather(paths, folder, chip=32, also=()):
    """Returns the list of files written, or raises Stop. chip: the Logic node's, in KB. also: backups only read,
    for the report."""
    target = Target(chip)
    chosen = list(dict.fromkeys(os.path.abspath(p) for p in paths))
    backups = [Backup(p) for p in chosen]
    others = [Backup(p) for p in dict.fromkeys(os.path.abspath(p) for p in also) if p not in chosen]
    gathering = Gathering(target)
    skipped = []
    for backup in backups:
        if not backup.has_conditionals():
            skipped.append((backup.name, 'no conditionals of a kind this tool reads'))
            continue
        if backup.kind is None:
            raise Stop(f'{backup.file}: it has conditionals, but isn\'t a Tower LCC or a Signal LCC-32H as this tool '
                       'knows them')
        if backup.version and backup.version not in KINDS[backup.kind]['versions']:
            raise Stop(f'{backup.file}: a {backup.kind} with software {backup.version}. This tool knows only '
                       + ', '.join(KINDS[backup.kind]['versions']) + ', whose numbers may differ')
        if backup.version is None:
            gathering.notes.append(f'{backup.name}: its software version isn\'t in the file name, so it was taken to be '
                                   + KINDS[backup.kind]['versions'][0] + '.')
        before = len(gathering.conditionals)
        gathering.add(backup)
        if len(gathering.conditionals) == before:
            skipped.append((backup.name, 'all its conditionals are blocked'))
    problems = gathering.check()
    os.makedirs(folder, exist_ok=True)
    written = []

    def write(name, text):
        path = os.path.join(folder, name)
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        written.append(path)

    write('report.md', report(gathering, backups + others, skipped, problems))
    if problems:
        raise Stop(' '.join(filter(None, ['they don\'t fit: ' + '; '.join(problems) + '. See ' + written[0] + '.',
                                          gathering.bigger_chip()])))
    write('logic_node_restore.txt', '\n'.join(gathering.restore_lines()) + '\n')
    for backup, moved in gathering.moved.items():
        name = re.sub(r'[^A-Za-z0-9._-]+', '_', backup.name).strip('_')
        write(f'block.{backup.node_id}.{name}.txt', '\n'.join(gathering.block_lines(moved)) + '\n')
    return written


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[1].strip())
    parser.add_argument('backups', nargs='+', help='JMRI backup files to convert')
    parser.add_argument('--also', nargs='+', default=[], help='JMRI backup files only read, to check events against')
    parser.add_argument('--chip', type=int, choices=sorted(CDI_FOR), default=32,
                        help='the Logic node\'s settings chip in KB: 32 (64 conditionals, 8 track circuits received) '
                             'or 64 (128 and 64). Default 32')
    parser.add_argument('-o', '--output', help='folder for the files written (default: "converted" next to the first backup)')
    args = parser.parse_args()
    folder = args.output or os.path.join(os.path.dirname(os.path.abspath(args.backups[0])), 'converted')
    try:
        for path in gather(args.backups, folder, chip=args.chip, also=args.also):
            print('wrote', path)
    except Stop as stop:
        print('Not converted:', stop)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
