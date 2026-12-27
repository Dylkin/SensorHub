import re
from pathlib import Path

source = Path(__file__).parent / "onx-step-measurements-global.txt"
targets = (
    "CN_2X1_1R25_90DEG_3",
    "CN_2X1_1R25_90DEG_1_1",
    "CN_2X1_1R25_90DEG_2_1",
    "CN_4X1_2R0_180DEG_SHOUHAN_2",
    "CN_4X1_2R0_180DEG_SHOUHAN_1_1",
    "CN_4X1_2R54_180DEG_HCH_1",
    "CN_AFC01-S04FCC_1",
    "CN_AFC24-S24FIA_2",
    "CN_AFC24-S24FIA_1_1",
    "CN_AFC24-S30FIA_1",
    "CN_MICROSD_TF01A_SMD_1",
    "IPX_1",
    "LED0603_2",
    "LED0603_1_1",
    "SW_KEY_KFC-A36-03A_2",
    "SW_KEY_KFC-A36-03A_1_1",
    "SW_PULL_SS-1290H_1",
    "USB_TYPE_CF-16P-2MD_073_1",
)

lines = source.read_text(encoding="utf-8").splitlines()
for target in targets:
    line = next(line for line in lines if f"->{target} (" in line)
    match = re.search(r"\(([-0-9., ]+)\) TAG", line)
    values = [float(value) for value in match.group(1).split(",")]
    xmin, ymin, zmin, xmax, ymax, zmax = values
    bbox = (xmin + 39, ymin + 27.25, xmax + 39, ymax + 27.25)
    center = ((bbox[0] + bbox[2]) / 2, (bbox[1] + bbox[3]) / 2)
    print(
        target,
        "bbox XY:",
        " × ".join(f"{value:.3f}" for value in bbox),
        "center:",
        " × ".join(f"{value:.3f}" for value in center),
        "height:",
        f"{zmax:.3f}",
    )
