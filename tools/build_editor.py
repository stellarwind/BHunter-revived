"""Build the original editor separately from game release binaries.

Run python tools/build_editor.py (the same compiler and output options as
build_game.py apply). Output defaults to build/editor on Windows and
build/linux-x86/editor on Linux. Supply your own GAME_DATA/Bhunter.bin.

BHunter-editor --help lists loading, saving and validation options.
"""

from build_gcc import main


if __name__ == "__main__":
    main(editor=True)
