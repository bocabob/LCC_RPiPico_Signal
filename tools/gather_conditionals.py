"""
gather_conditionals.py -- gathers the conditionals of RR-CirKits nodes into one file to restore onto this node, and
with --masts, the masts of Signal LCC-32H nodes too.

    py -3 tools/gather_conditionals.py BACKUP... [--also BACKUP...] [--chip 64] [--masts | --masts-only | --masts-of 32H...]
                                       [--blank-unused cleared|set ...] [-o FOLDER]

Each BACKUP is a file saved with "Backup..." in a node's configuration window in JMRI. The nodes it converts:

    Tower LCC        software rev-C7e1
    Signal LCC-32H   software rev-C1c

--chip 64 is for a node built for a 64 KB settings chip: 128 conditionals and 64 received track circuits,
rather than 64 and 32 (a Logic node's 32 KB build has 8). Backups of other nodes, and those after --also, are only read: the report says which nodes use the events that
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

Signal: --masts also moves the masts and individual lamps of the 32Hs among BACKUP, for a node that holds them with
the conditionals; --masts-only moves only those, for a node beside the one that holds the conditionals, and leaves
its conditionals and track circuits as they are. The restore file is then signal_node_restore.txt, and it replaces
every signal head and individual lamp on the node. The heads in a mast, and the lamp heads with a lamp under
individual control, keep their order and settings, numbered from 1 again. Each 32H's are on a pixel string of their
own, line 1 for the first 32H, then 2, 3 and 4, and the restore file makes those lines pixel strings (WS2811, as a
32H drives). Each value is checked against CDI.xml, whose numbers are the 32H's; a text longer than this node's is cut,
with a note. The block files also set the moved heads Disabled and the moved lamps In Use by Signal Head. The report
counts the events the node will list, as the firmware lists them, and names those that don't fit in 255.

Signal: --masts-of 32H... moves the masts of those 32Hs, as --masts does, and of the conditionals in BACKUP and in
those 32Hs only the groups that set them: a group is taken whole when one of its actions sends a Set Aspect, Lamp On
or Lamp Off event of the masts and lamps that move, and none sends one of another 32H's in the backups. The other
groups stay where they are, unblocked, and the report lists them with the reason. So each 32H's masts can go to a
Signal node of their own with the conditionals that set them, from one command each.

Signal: --blank-unused cleared leaves blank the moved masts' Aspect Cleared events that no other setting uses, in
these backups or here, so that the node neither sends nor lists them; set does the same for Aspect is Set. The
others are kept, and the report says which.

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

# Signal: the masts, by the 32H's names, which are this node's (signal_node_spec.md 9).
HEAD = 'Rule to Aspect.Signal Heads(%d).'
LAMP_HEAD = 'Individual Lamp Control.Lamp Heads(%d).'
DISABLED, ENABLED, LINKED = 0, 1, 2     # Signal Processing
INDIVIDUAL = 1                          # Lamp Assignment
RULES, LAMPS = 16, 3
PIXELS_RGB = 5                          # a line's Function: a string of WS2811 driver boards, as a 32H drives
STRINGS = 4                             # SIGNAL_STRINGS: pixel strings a node drives
LISTED = 255                            # LOGIC_NODE_EVENTS: events of each kind the node lists


class Stop(Exception):
    """A backup that can't be converted. Nothing is written."""


def setting_names(cdi_path=CDI):
    """Every setting's name as JMRI writes it in a backup: segment, then groups, then the setting, with (n) after a
    replicated group, counted from 0. A segment without a name is "seg" and its place among <cdi>'s elements."""
    return [name for name, _ in settings_of(cdi_path)]


def settings_of(cdi_path):
    """Every setting's name, as setting_names() gives it, with its element in the CDI."""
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
                names.append((prefix + name_of(child), child))

    for i, segment in enumerate(root):
        if segment.tag == 'segment':
            walk(segment, (name_of(segment) or f'seg{i}') + '.')
    return names


class Target:
    """This node, as its CDI lays it out: CDI.xml for a 32 KB chip, CDI_64KB.xml for a 64 KB one."""

    def __init__(self, chip=32):
        self.chip = chip
        self.cdi = os.path.basename(CDI_FOR[chip])
        self.elements = dict(settings_of(CDI_FOR[chip]))
        self.names = list(self.elements)
        known = set(self.names)
        self.conditionals = sum(1 for n in self.names if re.fullmatch(r'Conditionals\.Conditionals\(\d+\)\.Group Function', n))
        self.circuits = sum(1 for n in self.names if re.fullmatch(r'Track Circuits Received\.Circuits\(\d+\)\.Link', n))
        for n in (self.conditional(0, 'Group Function'), self.conditional(0, 'Actions(3).Event'), self.circuit(0, 'Link')):
            if n not in known:
                raise Stop(f'{self.cdi} has no setting "{n}": this tool needs updating')
        # Signal: the heads' and lamp heads' settings, named after their prefix.
        self.heads = sum(1 for n in self.names if re.fullmatch(r'Rule to Aspect\.Signal Heads\(\d+\)\.Signal Processing', n))
        self.lamp_heads = sum(1 for n in self.names if re.fullmatch(r'Individual Lamp Control\.Lamp Heads\(\d+\)\.Position', n))
        self.head_settings = [n[len(HEAD % 0):] for n in self.names if n.startswith(HEAD % 0)]
        self.lamp_settings = [n[len(LAMP_HEAD % 0):] for n in self.names if n.startswith(LAMP_HEAD % 0)]

    def choices(self, name):
        """The numbers a setting takes: its map's, or from its min to its max."""
        element = self.elements[name]
        values = [int(r.findtext('property')) for r in element.findall('map/relation')]
        if values:
            return values
        top = (1 << (8 * int(element.get('size', '1')))) - 1
        return range(int(element.findtext('min') or 0), int(element.findtext('max') or top) + 1)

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
    def __init__(self, target, masts=''):
        self.target = target
        self.masts = masts          # Signal: '', 'with' (the conditionals' and the masts') or 'only'
        self.conditionals = []      # (backup, its number counted from 1, {this node's setting: value})
        self.circuits = {}          # link -> (description, [(backup, its circuit number)])
        self.notes = []
        self.moved = {}             # backup -> [its numbers counted from 1]
        self.heads = []             # Signal: (backup, its head counted from 0, {setting after HEAD: value})
        self.lamp_heads = []        # Signal: (backup, its lamp head counted from 0, {setting after LAMP_HEAD: value})
        self.strings = []           # Signal: the 32Hs, one for each pixel string, line 1 first
        self.pick = None            # Signal, --masts-of: the moved masts' and lamps' events, which choose the groups
        self.elsewhere = {}         # Signal, --masts-of: the other 32Hs' such events -> the 32H's name
        self.left_out = []          # Signal, --masts-of: (backup, its numbers from 1, description, why)
        self.blanked = {}           # Signal, --blank-unused: the kind -> how many were left blank

    def circuit_for(self, backup, number, prefix, describe):
        link = backup.event(prefix % (number - 1) + 'Link Address')
        if link == BLANK:
            return None
        if link not in self.circuits:
            description = backup.get(prefix % (number - 1) + describe).strip() or f'{backup.name[:12]} {number}'
            self.circuits[link] = (description, [])
        self.circuits[link][1].append((backup, number))
        return list(self.circuits).index(link) + 1

    def picked(self, backup):
        """Signal, --masts-of: the numbers, from 0, of the conditionals in groups that set the moved masts and lamps
        and no other 32H's. The other groups go in left_out."""
        kind = KINDS[backup.kind]
        groups, group = [], []
        for n in range(CONDITIONALS):
            function = kind['function'][backup.number(f'Conditionals.Logic({n}).Function', kind['function'], 'a Function')]
            if function == BLOCKED:
                continue
            group.append(n)
            if function == LAST:
                groups.append(group)
                group = []
        if group:
            groups.append(group)
        chosen = set()
        for group in groups:
            sent = {backup.event(f'Conditionals.Logic({n}).Action({a}).Action Event') for n in group for a in range(4)
                    if backup.number(f'Conditionals.Logic({n}).Action({a}).Condition', range(7), 'an action Condition')}
            here = sent & self.pick
            there = sorted({self.elsewhere[e] for e in sent if e in self.elsewhere})
            if here and not there:
                chosen.update(group)
                continue
            why = (f'it sets masts here and on {", ".join(there)}' if here else
                   f'it sets masts on {", ".join(there)}' if there else 'it sets none of these masts')
            self.left_out.append((backup, [n + 1 for n in group],
                                  backup.get(f'Conditionals.Logic({group[0]}).Description'), why))
        return chosen

    def add(self, backup):
        kind = KINDS[backup.kind]
        prefix, describe, circuits = kind['circuits']
        chosen = self.picked(backup) if self.pick is not None else None
        moved = []
        for n in range(CONDITIONALS):
            p = f'Conditionals.Logic({n}).'
            function = kind['function'][backup.number(p + 'Function', kind['function'], 'a Function')]
            if function == BLOCKED or (chosen is not None and n not in chosen):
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

    # ------------------------------------------------------------ Signal: masts

    def copy(self, backup, key, name):
        """backup's value for key, checked as this node's setting name takes it. A text too long is cut."""
        element = self.target.elements[name]
        if element.tag == 'eventid':
            return backup.event(key)
        if element.tag == 'string':
            text = backup.get(key)
            room = int(element.get('size')) - 1
            if len(text) > room:
                self.notes.append(f'{backup.name}: {key} is "{text}", {len(text)} characters. Here it has '
                                  f'{room}: "{text[:room]}".')
            return text[:room]
        return backup.number(key, self.target.choices(name), 'a ' + name.rsplit('.', 1)[-1])

    def add_masts(self, backup):
        """A 32H's heads that are in a mast, and its lamp heads with a lamp under individual control, with every
        setting, on a pixel string of their own. Returns whether there were any."""
        if not self.target.heads:
            raise Stop(f'{self.target.cdi} has no signal heads: this tool needs updating')
        line = len(self.strings) + 1
        processing = self.target.choices(HEAD % 0 + 'Signal Processing')
        heads, mast = [], None
        h = 0
        while HEAD % h + 'Signal Processing' in backup.values:
            how = backup.number(HEAD % h + 'Signal Processing', processing, 'a Signal Processing')
            if how == ENABLED:
                mast = h
            elif how == LINKED and mast is None:
                self.notes.append(f'{backup.name}, head {h + 1}: Linked to Previous, with no Enabled head above it, so '
                                  'it is in no mast. It is left out.')
            elif how == DISABLED:
                mast = None
            if how == ENABLED or (how == LINKED and mast is not None):
                heads.append(h)
            h += 1
        lamp_heads = []
        assignment = self.target.choices(LAMP_HEAD % 0 + 'Appearance(0).Lamp Assignment')
        n = 0
        while LAMP_HEAD % n + 'Position' in backup.values:
            if any(backup.number(LAMP_HEAD % n + f'Appearance({i}).Lamp Assignment', assignment, 'a Lamp Assignment')
                   == INDIVIDUAL for i in range(LAMPS)):
                lamp_heads.append(n)
            n += 1
        if not heads and not lamp_heads:
            return False
        self.strings.append(backup)
        pixels = {}
        for h in heads:                     # every head takes the same values as the first
            values = {name: line if name == 'Line' else self.copy(backup, HEAD % h + name, HEAD % 0 + name)
                      for name in self.target.head_settings}
            self.heads.append((backup, h, values))
            position = values['Position']
            if position and position in pixels:
                self.notes.append(f'{backup.name}, heads {pixels[position] + 1} and {h + 1}: both on pixel {position}. Here '
                                  'the first one\'s lamps are shown.')
            pixels.setdefault(position, h)
        for n in lamp_heads:
            values = {name: line if name == 'Line' else self.copy(backup, LAMP_HEAD % n + name, LAMP_HEAD % 0 + name)
                      for name in self.target.lamp_settings}
            self.lamp_heads.append((backup, n, values))
        return True

    def mast_heads(self):
        """(head here counted from 0, its values) for each Enabled head: a mast's rules and events are its."""
        return [(t, values) for t, (_, _, values) in enumerate(self.heads) if values['Signal Processing'] == ENABLED]

    def individual_lamps(self):
        """(lamp head here counted from 0, lamp counted from 0, its values) for each lamp under individual control."""
        return [(t, i, values) for t, (_, _, values) in enumerate(self.lamp_heads) for i in range(LAMPS)
                if values[f'Appearance({i}).Lamp Assignment'] == INDIVIDUAL]

    def lists(self):
        """The events the node lists, consumed and produced, in the firmware's order (logic_node.c listConsumed()
        and listProduced()): [(event, what it is)], each event once, blanks left out. All of them, also those past
        LISTED. Lines that this file doesn't set are taken to be unused."""
        consumed, produced = {}, {}

        def add(events, event, what):
            if event != BLANK and event not in events:
                events[event] = what
        for i, (link, _) in enumerate(self.circuits.items()):
            if int(link.replace('.', ''), 16) % 8:
                for speed in range(8):
                    add(consumed, speed_event(link, speed), f'track circuit {i + 1} here, speed {speed}')
        for i, (_, _, c) in enumerate(self.conditionals):
            for which, used in zip((1, 2), uses(c['Logic Function'])):
                if used and c[f'Variable {which}.Source'] == 0:
                    for e in ('false', 'true'):
                        add(consumed, c[f'Variable {which}.Event to set {e}'], f'conditional {i + 1} here, Variable {which}')
        for t, h in self.mast_heads():
            for r in range(RULES):
                if h[f'Rule({r}).Rule Name']:
                    add(consumed, h[f'Rule({r}).Set Aspect'], f'head {t + 1} here ({h["Signal Description"]}), rule {r + 1}, Set Aspect')
        for t, i, lamp in self.individual_lamps():
            for e in ('Off', 'On'):
                add(consumed, lamp[f'Appearance({i}).Lamp {e}'], f'lamp head {t + 1} here, lamp {i + 1}, Lamp {e}')
        for i, (_, _, c) in enumerate(self.conditionals):
            for a in range(4):
                if c[f'Actions({a}).Send']:
                    add(produced, c[f'Actions({a}).Event'], f'conditional {i + 1} here, action {a + 1}')
        for t, h in self.mast_heads():
            link = h['Link Address']
            for speed in (range(1) if int(link.replace('.', ''), 16) % 8 == 0 else range(8)):
                add(produced, speed_event(link, speed), f'head {t + 1} here ({h["Signal Description"]}), track speed')
        for kind in ('Aspect is Set', 'Aspect Cleared'):
            for t, h in self.mast_heads():
                for r in range(RULES):
                    if h[f'Rule({r}).Rule Name']:
                        add(produced, h[f'Rule({r}).{kind}'], f'head {t + 1} here ({h["Signal Description"]}), rule {r + 1}, {kind}')
        return list(consumed.items()), list(produced.items())

    # ------------------------------------------------------------ the result

    def check(self, target=None):
        target = target or self.target
        problems = []
        if len(self.conditionals) > target.conditionals:
            problems.append(f'{len(self.conditionals)} conditionals, and this node has {target.conditionals}')
        if len(self.circuits) > target.circuits:
            problems.append(f'{len(self.circuits)} track circuits to receive, and this node has {target.circuits}')
        if len(self.heads) > target.heads:
            problems.append(f'{len(self.heads)} signal heads in masts, and this node has {target.heads}')
        if len(self.lamp_heads) > target.lamp_heads:
            problems.append(f'{len(self.lamp_heads)} lamp heads with lamps under individual control, and this node has '
                            f'{target.lamp_heads}')
        if len(self.strings) > STRINGS:
            problems.append(f'the masts of {len(self.strings)} Signal LCC-32H nodes, each on a pixel string of its own, '
                            f'and this node drives {STRINGS}')
        return problems

    def bigger_chip(self):
        """What to say when they don't fit, but would on a 64 KB chip."""
        if self.target.chip == 32 and not self.check(Target(64)):
            return 'They fit a Logic node with a 64 KB chip: run this again with --chip 64.'
        return ''

    def restore_lines(self):
        """The restore file, in the CDI's order. Every conditional and every received circuit is written, unless
        only masts move; with masts, every signal head and lamp head, and the lines of their pixel strings."""
        values = {}
        if self.masts != 'only':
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
        if self.masts:
            for line, backup in enumerate(self.strings):
                values[f'Lines.Lines({line}).Description'] = backup.name[:15]
                values[f'Lines.Lines({line}).Function'] = PIXELS_RGB
            for t in range(self.target.heads):
                if t < len(self.heads):
                    values.update({HEAD % t + name: value for name, value in self.heads[t][2].items()})
                else:
                    values[HEAD % t + 'Signal Processing'] = DISABLED
            for t in range(self.target.lamp_heads):
                if t < len(self.lamp_heads):
                    values.update({LAMP_HEAD % t + name: value for name, value in self.lamp_heads[t][2].items()})
                else:
                    values.update({LAMP_HEAD % t + f'Appearance({i}).Lamp Assignment': 0 for i in range(LAMPS)})
        unknown = set(values) - set(self.target.names)
        if unknown:
            raise Stop(f'not in {self.target.cdi}: ' + ', '.join(sorted(unknown)))
        return [f'{name}={values[name]}' for name in self.target.names if name in values]

    def elsewhere_used(self, backups):
        """Every event ID in the backups outside what moves here, with where it appears (where_used())."""
        skip = {(b, f'Conditionals.Logic({n - 1})') for b, moved in self.moved.items() for n in moved}
        moving = [(b, HEAD % h) for b, h, _ in self.heads] + [(b, LAMP_HEAD % n) for b, n, _ in self.lamp_heads]
        return where_used(backups, skip, moving)

    def blank_unused(self, backups, kinds):
        """Signal, --blank-unused: leaves blank the moved masts' events of these kinds ('Aspect is Set', 'Aspect
        Cleared') that no other setting uses: none in the backups, and here no conditional watches them and no mast
        or lamp acts on them. The others are kept, with a note."""
        found = self.elsewhere_used(backups)
        here = {}
        for i, (_, _, c) in enumerate(self.conditionals):
            for which in (1, 2):
                if c[f'Variable {which}.Source'] == 0:
                    for e in ('true', 'false'):
                        here.setdefault(c[f'Variable {which}.Event to set {e}'], f'conditional {i + 1} here')
        for t, h in self.mast_heads():
            for r in range(RULES):
                if h[f'Rule({r}).Rule Name']:
                    here.setdefault(h[f'Rule({r}).Set Aspect'], f'head {t + 1} here, rule {r + 1}')
        for t, i, lamp in self.individual_lamps():
            for e in ('Off', 'On'):
                here.setdefault(lamp[f'Appearance({i}).Lamp {e}'], f'lamp head {t + 1} here, lamp {i + 1}')
        for kind in kinds:
            self.blanked[kind] = 0
            for t, h in self.mast_heads():
                for r in range(RULES):
                    event = h[f'Rule({r}).{kind}']
                    if not h[f'Rule({r}).Rule Name'] or event == BLANK:
                        continue
                    users = found.get(event, [])[:1] or ([here[event]] if event in here else [])
                    if users:
                        self.notes.append(f'Head {t + 1} here ({h["Signal Description"]}), rule {r + 1}: its {kind} '
                                          f'{event} is kept, as {users[0]} uses it.')
                    else:
                        h[f'Rule({r}).{kind}'] = BLANK
                        self.blanked[kind] += 1

    def block_lines(self, backup):
        """What a moved node gets to block what moved: its conditionals, and its masts and individual lamps."""
        out = [f'Conditionals.Logic({n - 1}).Function=0' for n in self.moved.get(backup, [])]
        out += [f'{HEAD % h}Signal Processing={DISABLED}' for b, h, _ in self.heads if b is backup]
        out += [f'{LAMP_HEAD % n}Appearance({i}).Lamp Assignment=0' for b, n, values in self.lamp_heads if b is backup
                for i in range(LAMPS) if values[f'Appearance({i}).Lamp Assignment'] == INDIVIDUAL]
        return out


def mast_events(backup):
    """Signal: the events that set a 32H's masts and lamps: its Enabled heads' used rules' Set Aspect, and its
    individual lamps' Lamp On and Lamp Off, as add_masts() and lists() take them."""
    events, v = set(), backup.values
    for h in range(32):
        if v.get(HEAD % h + 'Signal Processing', '').strip() == str(ENABLED):
            events |= {v[HEAD % h + f'Rule({r}).Set Aspect'].strip().upper() for r in range(RULES)
                       if v.get(HEAD % h + f'Rule({r}).Rule Name', '0').strip() != '0'}
    for n in range(32):
        for i in range(LAMPS):
            a = LAMP_HEAD % n + f'Appearance({i}).'
            if v.get(a + 'Lamp Assignment', '').strip() == str(INDIVIDUAL):
                events |= {v[a + 'Lamp On'].strip().upper(), v[a + 'Lamp Off'].strip().upper()}
    return events - {BLANK}


def speed_event(link, speed):
    """A track circuit's event for a speed: its Link Address plus the speed."""
    value = int(link.replace('.', ''), 16) + speed
    return '.'.join(f'{(value >> shift) & 255:02X}' for shift in range(56, -8, -8))


def where_used(backups, skip, moving=()):
    """Every event ID in the backups, with where it appears. skip: keys of conditionals that move. moving: (backup,
    key prefix) of the heads and lamp heads that move."""
    found = {}
    prefixes = {}
    for backup, prefix in moving:
        prefixes.setdefault(backup, []).append(prefix)
    for backup in backups:
        mine = tuple(prefixes.get(backup, ()))
        for key, value in backup.values.items():
            value = value.strip().upper()
            if (EVENT.match(value) and value != BLANK and (backup, key.split('.Variable')[0].split('.Action')[0]) not in skip
                    and not (mine and key.startswith(mine))):
                found.setdefault(value, []).append(f'{backup.name}: {key}')
    return found


def report(gathering, backups, skipped, problems):
    conditionals, masts = gathering.masts != 'only', bool(gathering.masts)
    out = ['# ' + ('Gathered for the Signal node' if masts else 'Conditionals gathered for the Logic node'), '']
    if problems:
        out += ['**They don\'t fit:** ' + '; '.join(problems) + '. Nothing to restore was written. '
                + gathering.bigger_chip(), '', 'What each node needs:', '']
        if conditionals:
            out += ['| Node | Conditionals | Track circuits watched |', '|---|---|---|']
            for backup, moved in gathering.moved.items():
                links = {link for link, (_, users) in gathering.circuits.items() if any(b is backup for b, _ in users)}
                out.append(f'| {backup.name} | {len(moved)} | {len(links)} |')
            out.append('')
        if masts:
            out += ['| Node | Signal heads in masts | Lamp heads with lamps under individual control |', '|---|---|---|']
            for backup in gathering.strings:
                out.append(f'| {backup.name} | {sum(b is backup for b, _, _ in gathering.heads)} | '
                           f'{sum(b is backup for b, _, _ in gathering.lamp_heads)} |')
            out.append('')
    else:
        if conditionals:
            out += [f'{len(gathering.conditionals)} of {gathering.target.conditionals} conditionals and '
                    f'{len(gathering.circuits)} of {gathering.target.circuits} received track circuits are used, on a '
                    f'{"Signal" if masts else "Logic"} node with a {gathering.target.chip} KB chip.', '']
        if masts:
            out += [f'{len(gathering.heads)} of {gathering.target.heads} signal heads, in {len(gathering.mast_heads())} '
                    f'masts, and {len(gathering.lamp_heads)} of {gathering.target.lamp_heads} lamp heads are used, on '
                    f'{len(gathering.strings)} pixel string{"s" * (len(gathering.strings) != 1)}.', '']
    if gathering.pick is not None and not problems:
        out += ['The conditionals are the groups that set the masts and lamps of '
                + ', '.join(b.name for b in gathering.strings) + '.', '']
    if conditionals:
        out += ['## Conditionals', '', '| Here | From | Its number | Description |', '|---|---|---|---|']
        for i, (backup, n, s) in enumerate(gathering.conditionals):
            out.append(f'| {i + 1} | {backup.name} | {n} | {s["Description"]} |')
        if gathering.pick is not None:
            out += ['', '## Conditionals left out', '',
                    'Groups that set none of these masts, or also set another 32H\'s, stay where they are and are not '
                    'blocked:', '']
            if gathering.left_out:
                out += ['| From | Its numbers | Description of the first | Why |', '|---|---|---|---|']
                out += [f'| {b.name} | {numbers[0]}' + (f'-{numbers[-1]}' if len(numbers) > 1 else '') + f' | {d} | {why} |'
                        for b, numbers, d, why in gathering.left_out]
            else:
                out.append('- none')
        out += ['', '## Track circuits received', '', '| Here | Link | Description | Was |', '|---|---|---|---|']
        for i, (link, (description, users)) in enumerate(gathering.circuits.items()):
            was = ', '.join(f'{b.name} {n}' for b, n in dict.fromkeys(users))
            out.append(f'| {i + 1} | {link} | {description[:16]} | {was} |')
        out.append('')
    if masts:
        out += ['## Pixel strings', '', 'Restoring the file makes these lines pixel strings of WS2811 driver boards '
                '(RGB order), as a Signal LCC-32H drives. Wire each 32H\'s string to its line, in the same order.', '',
                '| Line | From |', '|---|---|']
        out += [f'| {line + 1} | {backup.name} |' for line, backup in enumerate(gathering.strings)]
        out += ['', '## Signal heads', '', '| Here | From | Its head | Description | Signal Processing | Pixel |',
                '|---|---|---|---|---|---|']
        how = {ENABLED: 'Enabled', LINKED: 'Linked to Previous'}
        for t, (backup, h, v) in enumerate(gathering.heads):
            out.append(f'| {t + 1} | {backup.name} | {h + 1} | {v["Signal Description"]} | {how[v["Signal Processing"]]} | '
                       f'line {v["Line"]}, {v["Position"]} |')
        if gathering.lamp_heads:
            out += ['', '## Lamp heads', '', '| Here | From | Its lamp head | Lamps under individual control | Pixel |',
                    '|---|---|---|---|---|']
            for t, (backup, n, v) in enumerate(gathering.lamp_heads):
                lamps = ', '.join(str(i + 1) for i in range(LAMPS) if v[f'Appearance({i}).Lamp Assignment'] == INDIVIDUAL)
                out.append(f'| {t + 1} | {backup.name} | {n + 1} | {lamps} | line {v["Line"]}, {v["Position"]} |')
        out.append('')
    if gathering.notes:
        out += ['## Notes', ''] + ['- ' + note for note in gathering.notes] + ['']
    consumed, produced = gathering.lists()
    out += ['## Event lists', '',
            f'The node lists {min(len(consumed), LISTED)} consumed and {min(len(produced), LISTED)} produced events from '
            f'these settings, of {LISTED} each. The lines that this file doesn\'t set are taken to be unused.', '']
    if gathering.blanked:
        out += ['Left blank, as nothing else uses them, so that the node neither sends nor lists them: '
                + ' and '.join(f'{n} {kind}' for kind, n in gathering.blanked.items()) + ' events.', '']
    for kind, events in (('consumed', consumed), ('produced', produced)):
        if len(events) > LISTED:
            out += [f'{len(events) - LISTED} {kind} events don\'t fit, and aren\'t listed. They still work, but the '
                    'node doesn\'t announce them, and doesn\'t answer when another node asks about them:', '']
            out += [f'- {event}, {what}' for event, what in events[LISTED:]] + ['']

    found = gathering.elsewhere_used(backups)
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
    mast_consumed = {event for event, what in consumed if ', Set Aspect' in what or ', Lamp O' in what}
    mast_produced = {event for event, what in produced if what.startswith('head ')}
    out += ['## Events to check', '']
    if conditionals:
        lonely_sent = [e for e in sent if e not in found and e not in watched and e not in mast_consumed]
        lonely_watched = [e for e in watched if e not in found and e not in sent and e not in mast_produced]
        out += ['Events that the moved conditionals send and no other setting in these backups uses. Something not '
                'backed up here, such as JMRI, may use them:', '']
        out += [f'- {e}, sent by {by(sent[e])}' for e in lonely_sent] or ['- none']
        out += ['', 'Events that the moved conditionals watch and no other setting in these backups uses. Something '
                'not backed up here, such as JMRI, may send them:', '']
        out += [f'- {e}, watched by {by(watched[e])}' for e in lonely_watched] or ['- none']
        out.append('')
    if masts:
        lonely = [(event, what) for event, what in consumed if event in mast_consumed and event not in found
                  and event not in sent and event not in mast_produced]
        out += ['Events that the moved masts and lamps act on and no other setting in these backups sends. Something '
                'not backed up here, such as JMRI, may send them:', '']
        out += [f'- {event}, {what}' for event, what in lonely] or ['- none']
        speeds = list(dict.fromkeys(what for event, what in produced if what.endswith('track speed')
                                    and event not in found and event not in gathering.circuits))
        out += ['', 'Masts whose track speeds no track circuit in these backups watches:', '']
        out += [f'- {what[:-len(", track speed")]}' for what in speeds] or ['- none']
        aspects = [event for event, what in produced if what.endswith(('Aspect is Set', 'Aspect Cleared'))]
        unused = [event for event in aspects if event not in found and event not in watched]
        out += ['', f'{len(unused)} of the masts\' {len(aspects)} Aspect is Set and Aspect Cleared events are used by no '
                'other setting in these backups. Leaving one blank takes it off the list.', '']
    if skipped:
        out += ['## Backups with nothing moved', ''] + [f'- {name}: {why}' for name, why in skipped]
    return '\n'.join(out).rstrip('\n') + '\n'


def gather(paths, folder, chip=32, also=(), masts='', masts_of=(), blank=()):
    """Returns (the files written, warnings to show), or raises Stop. chip: the node's, in KB. also: backups only
    read, for the report. masts (Signal): '' for the conditionals, 'with' for the 32Hs' masts too, 'only' for only
    the masts. masts_of (Signal): 32H backups whose masts move, with only the conditionals that set them. blank
    (Signal): 'cleared' and 'set', for the masts' Aspect Cleared and Aspect is Set events to leave blank when unused."""
    target = Target(chip)
    mast_files = list(dict.fromkeys(os.path.abspath(p) for p in masts_of))
    chosen = list(dict.fromkeys([os.path.abspath(p) for p in paths] + mast_files))
    backups = [Backup(p) for p in chosen]
    others = [Backup(p) for p in dict.fromkeys(os.path.abspath(p) for p in also) if p not in chosen]
    gathering = Gathering(target, 'with' if mast_files else masts)
    skipped = []
    checked = set()

    def check_version(backup):
        if backup.path in checked:
            return
        checked.add(backup.path)
        if backup.version and backup.version not in KINDS[backup.kind]['versions']:
            raise Stop(f'{backup.file}: a {backup.kind} with software {backup.version}. This tool knows only '
                       + ', '.join(KINDS[backup.kind]['versions']) + ', whose numbers may differ')
        if backup.version is None:
            gathering.notes.append(f'{backup.name}: its software version isn\'t in the file name, so it was taken to be '
                                   + KINDS[backup.kind]['versions'][0] + '.')

    moved_masts = set()
    if mast_files:                      # Signal: the masts first, as their events choose the conditionals
        for backup in backups:
            if backup.path not in mast_files:
                continue
            if backup.kind != 'Signal LCC-32H':
                raise Stop(f'{backup.file}: --masts-of takes backups of Signal LCC-32H nodes')
            check_version(backup)
            if gathering.add_masts(backup):
                moved_masts.add(backup.path)
        gathering.pick = set().union(*(mast_events(b) for b in backups if b.path in moved_masts))
        for b in backups + others:
            if b.kind == 'Signal LCC-32H' and b.path not in mast_files:
                for event in mast_events(b):
                    gathering.elsewhere.setdefault(event, b.name)
    for backup in backups:
        with_masts = bool(masts) and not mast_files and backup.kind == 'Signal LCC-32H'
        with_conditionals = masts != 'only' and backup.has_conditionals()
        if not with_masts and not with_conditionals:
            if backup.path not in moved_masts:
                skipped.append((backup.name, 'no masts of a Signal LCC-32H' if masts == 'only' else
                                'it has no masts and no lamps under individual control' if backup.path in mast_files
                                else 'no conditionals of a kind this tool reads'))
            continue
        if backup.kind is None:
            raise Stop(f'{backup.file}: it has conditionals, but isn\'t a Tower LCC or a Signal LCC-32H as this tool '
                       'knows them')
        check_version(backup)
        before = len(gathering.conditionals)
        if with_conditionals:
            gathering.add(backup)
        if with_masts and gathering.add_masts(backup):
            moved_masts.add(backup.path)
        if len(gathering.conditionals) == before and backup.path not in moved_masts:
            skipped.append((backup.name, 'it has no masts and no lamps under individual control' if masts == 'only'
                            else 'none of its conditionals set these masts'
                            if gathering.pick is not None and any(b is backup for b, _, _, _ in gathering.left_out)
                            else 'all its conditionals are blocked' + (', and it has no masts' if with_masts else '')))
    if blank:
        gathering.blank_unused(backups + others, [kind for word, kind in (('set', 'Aspect is Set'),
                                                                          ('cleared', 'Aspect Cleared')) if word in blank])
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
    write('signal_node_restore.txt' if gathering.masts else 'logic_node_restore.txt',
          '\n'.join(gathering.restore_lines()) + '\n')
    for backup in dict.fromkeys(list(gathering.moved) + gathering.strings):
        name = re.sub(r'[^A-Za-z0-9._-]+', '_', backup.name).strip('_')
        write(f'block.{backup.node_id}.{name}.txt', '\n'.join(gathering.block_lines(backup)) + '\n')
    warnings = [f'{len(events) - LISTED} {kind} events don\'t fit the node\'s list of {LISTED}: see {written[0]}'
                for kind, events in zip(('consumed', 'produced'), gathering.lists()) if len(events) > LISTED]
    return written, warnings


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[1].strip())
    parser.add_argument('backups', nargs='+', help='JMRI backup files to convert')
    parser.add_argument('--also', nargs='+', default=[], help='JMRI backup files only read, to check events against')
    parser.add_argument('--chip', type=int, choices=sorted(CDI_FOR), default=32,
                        help='the node\'s settings chip in KB: 32 (64 conditionals, 32 track circuits received) '
                             'or 64 (128 and 64). Default 32')
    which = parser.add_mutually_exclusive_group()
    which.add_argument('--masts', action='store_const', const='with', dest='masts', default='',
                       help='also move the masts and individual lamps of the Signal LCC-32H nodes among the backups')
    which.add_argument('--masts-only', action='store_const', const='only', dest='masts',
                       help='move only the masts and individual lamps, and leave the conditionals as they are')
    which.add_argument('--masts-of', nargs='+', default=[], metavar='32H',
                       help='move the masts of these Signal LCC-32H backups, and only the conditional groups that set them')
    parser.add_argument('--blank-unused', nargs='+', default=[], choices=['cleared', 'set'], metavar='cleared|set',
                        help='leave blank the moved masts\' Aspect Cleared (cleared) or Aspect is Set (set) events that '
                        'nothing else uses, so that the node neither sends nor lists them')
    parser.add_argument('-o', '--output', help='folder for the files written (default: "converted" next to the first backup)')
    args = parser.parse_args()
    if args.blank_unused and not (args.masts or args.masts_of):
        parser.error('--blank-unused needs --masts, --masts-only or --masts-of')
    folder = args.output or os.path.join(os.path.dirname(os.path.abspath(args.backups[0])), 'converted')
    try:
        written, warnings = gather(args.backups, folder, chip=args.chip, also=args.also, masts=args.masts,
                                   masts_of=args.masts_of, blank=args.blank_unused)
    except Stop as stop:
        print('Not converted:', stop)
        return 1
    for path in written:
        print('wrote', path)
    for warning in warnings:
        print('Note:', warning)
    return 0


if __name__ == '__main__':
    sys.exit(main())
