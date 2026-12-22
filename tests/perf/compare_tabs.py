"""Report medians for three A03 runs and check M1 page and pending counts."""
import argparse
from pathlib import Path
from statistics import median


def samples(folder, current):
    result = {}
    for run in (1, 2, 3):
        seen = set()
        for row in (folder / f"samples{run}.txt").read_text().splitlines():
            tag, *values = row.split()
            if tag == "pid":
                key = values[2], int(values[4])
                assert key not in seen
                seen.add(key)
                record = {}
                result.setdefault(key, []).append(record)
            elif tag == "firstEditMs":
                record["edit"] = float(values[0])
            elif tag in ("idle", "switched", "closed"):
                data = dict(zip(values[::2], values[1::2]))
                record[tag] = int(data["treeKiB"]) / 1024
                if current:
                    created, destroyed = map(int, data["inplace"].split("/"))
                    assert int(data["pending"]) == 0, (run, key, row)
                    if tag == "idle":
                        assert created == destroyed == 0, (run, key, row)
                    elif tag == "switched":
                        assert created - destroyed == int(key[0] != "plain"), (run, key, row)
                    else:
                        assert created == destroyed, (run, key, row)
        assert seen == {("empty", 0)} | {(k, n) for k in ("plain", "cpp", "math") for n in (1, 3, 8)}
    return result


def compare(folder):
    baseline = samples(Path(__file__).parent / "results/A03-3d70bdf-linux", False)
    current = samples(folder, True)
    print("kind,tabs,oldMiB,newMiB,savedPct,oldEditMs,newEditMs,switchedMiB,closedMiB")
    for key, rows in baseline.items():
        old = median(row["idle"] for row in rows)
        new = median(row["idle"] for row in current[key])
        fields = [key[0], str(key[1]), f"{old:.1f}", f"{new:.1f}", f"{100 * (1 - new / old):.1f}"]
        if key[1]:
            for group in (rows, current[key]):
                fields.append(f"{median(row['edit'] for row in group):.3f}")
            for phase in ("switched", "closed"):
                fields.append(f"{median(row[phase] for row in current[key]):.1f}")
        print(",".join(fields) if key[1] else ",".join(fields) + ",,,,")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    compare(parser.parse_args().folder)
