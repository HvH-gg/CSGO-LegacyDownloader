# CS:GO legacy vuln-patch Metamod:Source plugin build configuration (AMBuild 2.2).
#   python configure.py                  (from an empty build folder, e.g. build/linux)
#   ambuild
# Dependencies are looked up in deps/ (hl2sdk-csgo, mmsource-1.12) unless given explicitly;
# run ./fetch-deps.sh first to populate them.
import os, sys
from ambuild2 import run

here = os.path.dirname(os.path.abspath(__file__))
parser = run.BuildParser(sourcePath=sys.path[0], api='2.2')
parser.options.add_argument('--hl2sdk-root', type=str, dest='hl2sdk_root', default=os.path.join(here, 'deps'),
                            help='Folder that contains hl2sdk-csgo')
parser.options.add_argument('--mms-path', type=str, dest='mms_path', default=os.path.join(here, 'deps', 'mmsource-1.12'),
                            help='Metamod:Source 1.12 source tree')
parser.options.add_argument('--enable-debug', action='store_const', const='1', dest='debug', help='Debug symbols, no optimization')
parser.options.add_argument('--enable-optimize', action='store_const', const='1', dest='opt', help='Optimize')
parser.options.add_argument('--targets', type=str, dest='targets', default='x86', help='Target architecture (CS:GO servers are x86)')
parser.Configure()
