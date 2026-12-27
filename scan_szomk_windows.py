from pathlib import Path
from io import BytesIO
import json
import re

import requests
from bs4 import BeautifulSoup
from PIL import Image, ImageDraw

ROOT = Path(r"C:\DoIt\AIProjects\BLE_to_GSM\myszomk\windows")
ROOT.mkdir(parents=True, exist_ok=True)
CATEGORY = "https://myszomk.ru/product-category/dostup"
HEADERS = {"User-Agent": "Mozilla/5.0"}
response = requests.get(CATEGORY, headers=HEADERS, timeout=40)
response.raise_for_status()
soup = BeautifulSoup(response.text, "html.parser")
items = []
for product in soup.select(".products .product"):
    link = product.select_one('a[href*="/product/"]')
    if not link:
        continue
    text = product.get_text(" ", strip=True)
    match = re.search(r"Габариты\s*(\d+)\s*[×x]\s*(\d+)\s*[×x]\s*(\d+)\s*мм", text, re.I)
    if not match:
        continue
    dims = tuple(map(int, match.groups()))
    length, width, height = dims
    if not (95 <= length <= 200 and 65 <= width <= 120 and 18 <= height <= 50):
        continue
    image = product.select_one("img")
    if not image:
        continue
    url = image.get("src") or ""
    marker = "/webp-express/webp-images/doc-root/"
    if marker in url:
        url = "https://myszomk.ru/" + url.split(marker, 1)[1]
    if url.endswith(".webp"):
        url = url[:-5]
    items.append({"model": link["href"].rstrip("/").split("/")[-1].upper(), "url": link["href"], "dims": dims, "image": url})

(ROOT / "candidates.json").write_text(json.dumps(items, ensure_ascii=False, indent=2), encoding="utf-8")
print("candidates", len(items))

tiles = []
for item in items:
    try:
        image_response = requests.get(item["image"], headers=HEADERS, timeout=30)
        image_response.raise_for_status()
        image = Image.open(BytesIO(image_response.content)).convert("RGB")
        item["local"] = str(ROOT / (item["model"] + ".jpg"))
        image.save(item["local"], quality=95)
        image.thumbnail((220, 190))
        tile = Image.new("RGB", (240, 230), "white")
        tile.paste(image, ((240 - image.width) // 2, 32 + (190 - image.height) // 2))
        draw = ImageDraw.Draw(tile)
        draw.text((6, 6), f'{item["model"]}  {item["dims"][0]}x{item["dims"][1]}x{item["dims"][2]}', fill="black")
        tiles.append(tile)
    except Exception as error:
        print(item["model"], error)

for page, start in enumerate(range(0, len(tiles), 20), 1):
    chunk = tiles[start:start + 20]
    cols = 4
    rows = (len(chunk) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * 240, rows * 230), "#dddddd")
    for index, tile in enumerate(chunk):
        sheet.paste(tile, ((index % cols) * 240, (index // cols) * 230))
    out = ROOT / f"contact-{page}.jpg"
    sheet.save(out, quality=90)
    print(out, out.stat().st_size)
