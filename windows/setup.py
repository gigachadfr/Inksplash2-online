"""Old Windows layout (windows\\setup.bat): builds the game in windows\\Splatoon2 from the files in windows\\game.
The installer itself is tools/install/setup.py (also used by the Inksplash2 launcher)."""
import importlib.util, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
# (the embedded python of setup.bat only imports from its own folder: load the installer by its path)
spec = importlib.util.spec_from_file_location('inksplash2_setup', os.path.join(HERE, '..', 'tools', 'install', 'setup.py'))
setup = importlib.util.module_from_spec(spec)
spec.loader.exec_module(setup)
setup.main(['--legacy-windows', HERE] + sys.argv[1:])
