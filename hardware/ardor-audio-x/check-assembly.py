"""Reconcile KiCad front positions with both assembly choices and the stock snapshot."""
import csv
from pathlib import Path

ROOT = Path(__file__).parent
HAND = {"C202", "C203", "D203", "D204", "D303", "D304", "D305", "D306"}


def rows(path):
    with (ROOT / path).open(newline="", encoding="utf-8") as file:
        return list(csv.DictReader(file))


def parts(path):
    result = {}
    for row in rows(path):
        for ref in row["Designator"].split(","):
            assert ref not in result, ref
            result[ref] = row["LCSC Part #"]
    return result


def check(folder, expected):
    assert parts(folder / "JLCPCB_BOM.csv") == expected
    cpl = rows(folder / "JLCPCB_CPL.csv")
    assert len(cpl) == len(expected)
    assert {row["Designator"] for row in cpl} == set(expected)
    for row in cpl:
        pos = positions[row["Designator"]]
        assert row["Layer"] == "Top" and pos["Side"] == "top"
        for col, native in [("Mid X", "PosX"), ("Mid Y", "PosY"), ("Rotation", "Rot")]:
            assert float(row[col]) == float(pos[native]), row


positions = {row["Ref"]: row for row in rows("review/positions.csv")}
full = parts("JLCPCB_BOM.csv")
assert len(full) == 101 and set(full) == set(positions)
check(Path("."), full)
check(Path("hand-finish"), {r: c for r, c in full.items() if r not in HAND})
assert parts("hand-finish/fit-by-hand.csv") == {r: full[r] for r in HAND}
assert set(full.values()) == {r["supplier_part_number"] for r in rows(".pcba-workflow/sourcing-lock.csv")}
for row in rows(".pcba-workflow/sourcing-lock.csv"):
    assert int(row["stock_quantity"]) >= int(row["order_quantity"])
    assert all(full[r] == row["supplier_part_number"] for r in row["reference"].split(","))
print("101 top placements or 93 top + 8 hand. Native positions and dated two-board stock agree.")
