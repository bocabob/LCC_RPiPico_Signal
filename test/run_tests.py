"""Runs this node's PC tests.

    py -3 test/run_tests.py

1. The files that are copied or generated are up to date: logic_engine.c and .h, and what
   tools/make_from_cdi.py makes from CDI.xml.
2. test_logic_node.c: the logic and the signals, on a simulated bus and chip.
3. test_firmware.cpp: the whole firmware with the LCC library, as JMRI sees it.
4. test_gather_conditionals.py: the converter.

2 and 3 run twice, for each chip size the node builds for: 32 KB and 64 KB.

It needs the LCC_RPiPico_Common folder next to this one, for the compiler and the RISC-V runner that
the engine's own tests use, and the I2C_EEPROM library that the firmware uses (see the README).
"""
import concurrent.futures
import glob
import os
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True          # no __pycache__ folder in either repo

HERE = os.path.dirname(os.path.abspath(__file__))
NODE = os.path.dirname(HERE)
COMMON = os.path.join(os.path.dirname(NODE), 'LCC_RPiPico_Common')
ENGINE = os.path.join(COMMON, 'logic_engine')
LIBRARIES = [os.path.join(os.path.dirname(NODE), 'libraries'), os.path.expanduser('~/Documents/Arduino/libraries'),
             os.path.expanduser('~/Arduino/libraries')]

if not os.path.isdir(ENGINE):
    sys.exit(f'{ENGINE} not found: put the LCC_RPiPico_Common folder next to this one.')
sys.path[0] = os.path.join(ENGINE, 'test')
sys.path.insert(1, os.path.join(NODE, 'tools'))

import make_from_cdi
import run_tests as engine_tests        # LCC_RPiPico_Common's, not this file
import rv32_run

CHIPS = (32768, 65536)                  # I2C_DEVICESIZE of each build


def read(*path):
    with open(os.path.join(*path), encoding='utf-8') as file:
        return file.read()


def out_of_date():
    """What has to be copied or generated again."""
    old = [f'{name}: copy the one in LCC_RPiPico_Common/logic_engine here'
           for name in ('logic_engine.c', 'logic_engine.h') if read(ENGINE, name) != read(NODE, name)]
    for name, text in make_from_cdi.outputs().items():
        if not os.path.exists(os.path.join(NODE, name)) or read(NODE, name) != text:
            old.append(f'{name}: run tools/make_from_cdi.py')
    return old


def build_firmware(compiler, folder, flags):
    """The sketch and everything in it, apart from the parts that need the Pico."""
    chip = [found for place in LIBRARIES for found in glob.glob(os.path.join(place, 'I2C_EEPROM'))]
    if not chip:
        sys.exit('The I2C_EEPROM library is not in ' + ' or '.join(LIBRARIES))
    options = ['-march=rv32im', '-mabi=ilp32', '-mno-relax', '-O1', '-ffunction-sections', '-fdata-sections',
               '-I', os.path.join(HERE, 'pc'), '-I', chip[0], *flags, '-c']
    ours = ['-fsanitize=undefined', '-fsanitize-trap=all', '-Wall', '-Werror']
    cpp = ['-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fno-use-cxa-atexit']
    library = [file for part in ('openlcb', 'drivers/canbus', 'utilities')
               for file in glob.glob(os.path.join(NODE, 'src', part, '*.c'))]
    for flags, files in (
            (options, library + [os.path.join(NODE, 'openlcb_user_config.c'), os.path.join(ENGINE, 'test', 'rv32_start.c')]),
            (options + cpp, [os.path.join(chip[0], 'I2C_eeprom.cpp'), os.path.join(NODE, 'src/pico/rpi_pico_drivers.cpp')]),
            (options + ours, [os.path.join(NODE, name) for name in ('logic_node.c', 'logic_engine.c', 'signal_engine.c')]),
            (options + ours + cpp, [os.path.join(NODE, name) for name in ('callbacks.cpp', 'config_mem_helper.cpp', 'NodeIdentity.cpp')]
             + [os.path.join(HERE, 'test_firmware.cpp')])):
        subprocess.run([compiler, *flags, *files], check=True, cwd=folder)
    program = os.path.join(folder, 'test_firmware.elf')
    subprocess.run([compiler, '-march=rv32im', '-mabi=ilp32', '-mno-relax', '-nostdlib',
                    '-Wl,-e,_start,--gc-sections,--no-warn-rwx-segments',
                    *glob.glob(os.path.join(folder, '*.o')), '-lgcc', '-o', program], check=True)
    return program


def run(program):
    code, output = rv32_run.run(program)
    return code, output.decode(errors='replace')


def main():
    compiler = engine_tests.find_compiler()
    failed = False
    for problem in out_of_date():
        print('OUT OF DATE  ' + problem)
        failed = True
    logic = [os.path.join(HERE, 'test_logic_node.c')] + [os.path.join(NODE, name) for name in ('logic_node.c', 'logic_engine.c', 'signal_engine.c')]
    with tempfile.TemporaryDirectory() as folder:
        programs = []
        for size in CHIPS:
            flags = [f'-DI2C_DEVICESIZE={size}']
            for name, build in (('The logic', lambda f: engine_tests.build(compiler, logic, f, flags)),
                                ('The whole firmware', lambda f: build_firmware(compiler, f, flags))):
                place = os.path.join(folder, f'{name.split()[-1]}{size // 1024}')
                os.mkdir(place)
                programs.append((f'{name}, {size // 1024} KB', build(place)))
        with concurrent.futures.ProcessPoolExecutor() as pool:   # the four take minutes; at once, less
            for (name, _), (code, output) in zip(programs, pool.map(run, [program for _, program in programs])):
                print(f'{name}: {output}', end='')
                failed = failed or code != 0
    converter = subprocess.run([sys.executable, '-B', os.path.join(HERE, 'test_gather_conditionals.py')], capture_output=True)
    print(f'The converter: {converter.stdout.decode(errors="replace")}{converter.stderr.decode(errors="replace")}', end='')
    failed = failed or converter.returncode != 0
    print('FAILED' if failed else 'PASSED')
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
