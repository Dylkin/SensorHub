from urllib.parse import urljoin

import requests
from bs4 import BeautifulSoup

URLS = [
    "https://www.waveshare.com/solar-power-manager.htm",
    "https://www.waveshare.com/a7670e-cat-1-gnss-hat.htm",
    "https://www.waveshare.com/wiki/Solar_Power_Manager",
]
headers = {"User-Agent": "Mozilla/5.0"}
for url in URLS:
    print(f"\nPAGE {url}")
    response = requests.get(url, headers=headers, timeout=30)
    print("STATUS", response.status_code)
    response.raise_for_status()
    soup = BeautifulSoup(response.text, "html.parser")
    for image in soup.find_all("img"):
        candidates = [
            image.get("src"),
            image.get("data-src"),
            image.get("data-original"),
            image.get("data-lazy-src"),
        ]
        source = next((value for value in candidates if value), None)
        if source:
            print("IMG", urljoin(url, source), "ALT", image.get("alt", ""))
    for link in soup.find_all("a", href=True):
        text = " ".join(link.get_text(" ", strip=True).split())
        href = urljoin(url, link["href"])
        if any(term in (text + " " + href).lower() for term in ["manual", "schematic", "drawing", "dimension"]):
            print("LINK", text, href)
