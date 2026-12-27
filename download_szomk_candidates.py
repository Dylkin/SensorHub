from pathlib import Path
from io import BytesIO
from urllib.parse import urlparse

import requests
from bs4 import BeautifulSoup
from PIL import Image, ImageDraw

ROOT = Path(r"C:\DoIt\AIProjects\BLE_to_GSM\myszomk")
MODELS = ["ak-h-57", "ak-r-22", "ak-r-58", "ak-r-111"]
HEADERS = {"User-Agent": "Mozilla/5.0"}

for model in MODELS:
    page = requests.get(f"https://myszomk.ru/product/{model}", headers=HEADERS, timeout=30)
    page.raise_for_status()
    soup = BeautifulSoup(page.text, "html.parser")
    summary = soup.select_one(".summary")
    details = soup.select_one("#tab-additional_information") or soup.select_one(".woocommerce-product-attributes")
    print("\n", model.upper())
    print((summary.get_text(" ", strip=True) if summary else "")[:600])
    print(details.get_text(" ", strip=True) if details else "")
    urls = []
    for image in soup.select(".woocommerce-product-gallery img"):
        url = image.get("data-large_image") or image.get("src")
        if not url:
            continue
        marker = "/webp-express/webp-images/doc-root/"
        if marker in url:
            url = url.split(marker, 1)[1]
            url = "https://myszomk.ru/" + url
        if url.endswith(".webp"):
            url = url[:-5]
        if url not in urls:
            urls.append(url)
    folder = ROOT / model
    folder.mkdir(parents=True, exist_ok=True)
    tiles = []
    for index, url in enumerate(urls, 1):
        response = requests.get(url, headers=HEADERS, timeout=30)
        response.raise_for_status()
        image = Image.open(BytesIO(response.content)).convert("RGB")
        name = Path(urlparse(url).path).name
        (folder / name).write_bytes(response.content)
        image.thumbnail((300, 260))
        tile = Image.new("RGB", (320, 300), "white")
        tile.paste(image, ((320 - image.width) // 2, 30 + (260 - image.height) // 2))
        ImageDraw.Draw(tile).text((10, 8), f"{index}: {name}", fill="black")
        tiles.append(tile)
    cols = 3
    rows = (len(tiles) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * 320, rows * 300), "#dddddd")
    for index, tile in enumerate(tiles):
        sheet.paste(tile, ((index % cols) * 320, (index // cols) * 300))
    out = ROOT / f"{model}-contact.jpg"
    sheet.save(out, quality=90)
    print("images", len(tiles), "sheet", out.stat().st_size)
