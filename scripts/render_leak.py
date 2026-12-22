from playwright.sync_api import sync_playwright

with sync_playwright() as p:
    b = p.chromium.launch()
    page = b.new_page(viewport={"width": 1200, "height": 900}, device_scale_factor=2)
    page.goto("file:///home/z/my-project/scripts/leak_pinout.html")
    card = page.locator(".card")
    bb = card.bounding_box()
    page.set_viewport_size({"width": int(bb["width"] + bb["x"] * 2), "height": int(bb["height"] + bb["y"] * 2)})
    card.screenshot(path="/home/z/my-project/download/распиновка-пролив.png")
    b.close()
print("done")
