"""Repo-relative paths for every script in tools/.

The game is not redistributed: point ARK_GAME at your own install, or accept
the default location.
"""
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MOD = ROOT / 'mod'
DUMP = ROOT / 'dump' / 'dump.cs'

GAME = Path(os.environ.get('ARK_GAME', r'C:\Program Files\Ark ReCode\GameAssembly.dll'))
GAME_EXE = GAME.with_name('Ark ReCode.exe')


def need_game():
    """True when GameAssembly.dll is available; otherwise skip the check."""
    if GAME.exists():
        return True
    print('SKIP: GameAssembly.dll not found at', GAME)
    print('      set ARK_GAME=<path to GameAssembly.dll> to run this check')
    return False


def newest_out():
    """Newest mod/out* directory, or mod/out when nothing was built yet."""
    cands = [p for p in MOD.glob('out*') if p.is_dir()]
    cands.sort(key=lambda p: p.stat().st_mtime)
    return cands[-1] if cands else MOD / 'out'
