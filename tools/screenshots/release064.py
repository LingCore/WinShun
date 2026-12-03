"""Export the 0.64.0 poster: the file selected in Explorer framed (#548).

Shoot first, with the release's program:
    tools\\screenshots\\run.ps1 -Scene scenes\\release064.txt -Exe <dist\\...\\WinShun\\WinShun.exe>
then keep the shot whose result is framed (work\\shots\\L-typing-frame1..3.png) as
work\\shots\\L-typing-frame.png and run this: docs\\images\\typing-frame.jpg.
"""

from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import shots


def main():
    work = shots.HERE / "work"
    todo = [job for job in shots.jobs(("readme",), work / "shots", work / "out") if job[2].stem == "typing-frame"]
    if not todo:
        sys.exit("no shot yet: work/shots/L-typing-frame.png")
    for job in todo:
        print("Exported", shots.run(job), flush=True)


if __name__ == "__main__":
    main()
