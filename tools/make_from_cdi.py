"""Makes everything that comes from CDI.xml. Run it whenever CDI.xml changes:

    py -3 tools/make_from_cdi.py

CDI.xml is the one to edit. It describes the settings on a 32 KB chip. This makes:

- CDI_64KB.xml, for a 64 KB chip (logic_node_spec.md 7.1): 128 conditionals and 64 track circuits
  received, which move above the conditionals, and the signal heads and lamp heads above those
  (signal_node_spec.md 7.1). Every name stays the same, so JMRI restores a file saved from either
  build onto the other.
- cdi_layout.h and cdi_layout_64kb.h, which config_mem_helper.cpp checks logic_settings.h against.
- The two _cdi_data[] arrays in openlcb_user_config.c.

It uses LCC_RPiPico_Common/cdi_to_c_array.py. test/run_tests.py checks that all of it is up to date.
"""
import os
import subprocess
import sys
import tempfile

NODE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(os.path.dirname(NODE), 'LCC_RPiPico_Common', 'cdi_to_c_array.py')
ARRAYS = 'openlcb_user_config.c'

# What changes for 64 KB, and how many times each must be found.
CHANGES = [
    ('<segment origin="9472" space="253">\n        <name>Track Circuits Received</name>\n        <group replication="32">',
     '<segment origin="16896" space="253">\n        <name>Track Circuits Received</name>\n        <group replication="64">', 1),
    ('<segment origin="2048" space="253">\n        <name>Conditionals</name>\n        <group replication="64">',
     '<segment origin="2048" space="253">\n        <name>Conditionals</name>\n        <group replication="128">', 1),
    ('other conditional (1-64), clock time (1-8) or track circuit received (1-32).',
     'other conditional (1-128), clock time (1-8) or track circuit received (1-64).', 2),
    ('track circuit received (1-64).</description>\n                    <min>0</min>\n                    <max>64</max>',
     'track circuit received (1-64).</description>\n                    <min>0</min>\n                    <max>128</max>', 2),
    ('<group replication="64" offset="10">\n            <name>Conditionals</name>',
     '<group replication="128" offset="10">\n            <name>Conditionals</name>', 1),
    ('<segment origin="10240" space="253">\n        <name>Rule to Aspect</name>',
     '<segment origin="18432" space="253">\n        <name>Rule to Aspect</name>', 1),
    ('<segment origin="28160" space="253">\n        <name>Individual Lamp Control</name>',
     '<segment origin="36352" space="253">\n        <name>Individual Lamp Control</name>', 1),
]

ARRAY_START = '\nstatic const uint8_t _cdi_data[] = {\n'
ARRAYS_HEAD = '\n// CDI.xml, or CDI_64KB.xml for a 64 KB chip: made by tools/make_from_cdi.py.\n#if I2C_DEVICESIZE == 65536'


def read(name):
    with open(os.path.join(NODE, name), encoding='utf-8') as file:
        return file.read()


def cdi_64kb(text):
    for old, new, count in CHANGES:
        if text.count(old) != count:
            raise SystemExit(f'CDI.xml has {text.count(old)} of {old!r}, not {count}: change make_from_cdi.py to match.')
        text = text.replace(old, new)
    return text


def run_tool(folder, xml, *options):
    output = os.path.join(folder, options[-1])
    subprocess.run([sys.executable, '-B', TOOL, os.path.join(folder, xml), *options[:-1], '-o', output],
                   check=True, capture_output=True)
    with open(output, encoding='utf-8') as file:
        return file.read()


def rows(text):
    """The bytes of an array that cdi_to_c_array.py made, one line for each line of the CDI."""
    return text.split('.cdi = {\n')[1].split('\n},')[0] + '\n'


def with_arrays(source, rows32, rows64):
    """openlcb_user_config.c with its two arrays made again."""
    start = source.find(ARRAYS_HEAD)
    if start >= 0:
        end = source.index('\n#endif\n', start) + len('\n#endif\n')
    else:                                                       # one array, as cdi_to_c_array.py makes it
        start = source.index(ARRAY_START)
        end = source.index('\n};\n', start) + len('\n};\n')
    arrays = (ARRAYS_HEAD + ARRAY_START + rows64 + '};\n#else' + ARRAY_START + rows32 + '};\n#endif\n')
    return source[:start] + arrays + source[end:]


def outputs():
    """Each file this makes, with what it should hold."""
    cdi = read('CDI.xml')
    made = {'CDI_64KB.xml': cdi_64kb(cdi)}
    with tempfile.TemporaryDirectory() as folder:
        for name in ('CDI.xml', 'CDI_64KB.xml'):
            with open(os.path.join(folder, name), 'w', encoding='utf-8', newline='\n') as file:
                file.write(cdi if name == 'CDI.xml' else made[name])
        made['cdi_layout.h'] = run_tool(folder, 'CDI.xml', '--layout', 'cdi_layout.h')
        made['cdi_layout_64kb.h'] = run_tool(folder, 'CDI_64KB.xml', '--layout', 'cdi_layout_64kb.h')
        made[ARRAYS] = with_arrays(read(ARRAYS), rows(run_tool(folder, 'CDI.xml', 'array32.txt')),
                                   rows(run_tool(folder, 'CDI_64KB.xml', 'array64.txt')))
    return made


def main():
    for name, text in outputs().items():
        if os.path.exists(os.path.join(NODE, name)) and read(name) == text:
            continue
        with open(os.path.join(NODE, name), 'w', encoding='utf-8', newline='\n') as file:
            file.write(text)
        print(f'{name} made again')
    print('Everything from CDI.xml is up to date.')


if __name__ == '__main__':
    sys.exit(main())
