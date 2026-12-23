# Merge EZ31865 pinout html into tab-4 of the pinout page (both repos), scoped under #ezwrap.
import re

SRC_CSS = '/tmp/ez_style.css'
SRC_BODY = '/tmp/ez_body.html'
WRAP_CSS = '#ezwrap'
TARGETS = [
    '/home/z/my-project/test_repo/docs/raspinovka-esp32-s3.html',
    '/home/z/my-project/repo-ui/pinout.html',
]

css = open(SRC_CSS, encoding='utf-8').read()
css = re.sub(r'/\*.*?\*/', '', css, flags=re.S)

def scope_block(block):
    m = re.match(r'\s*([^{}]+)\{', block)
    sels = [s.strip() for s in m.group(1).split(',')]
    out = []
    for s in sels:
        if s == ':root':
            out.append(WRAP_CSS)
        elif s == '*':
            out.append(f'{WRAP_CSS} *')
        else:
            out.append(f'{WRAP_CSS} {s}')
    return ', '.join(out) + block[m.end()-1:]

def scope_css(css):
    res, i = [], 0
    while i < len(css):
        j = css.find('{', i)
        if j == -1:
            break
        head = css[i:j]
        hs = head.strip()
        if hs.startswith('@media'):
            depth, k = 0, j
            while k < len(css):
                if css[k] == '{': depth += 1
                elif css[k] == '}':
                    depth -= 1
                    if depth == 0: break
                k += 1
            res.append(f'{hs}{{' + scope_css(css[j+1:k]) + '}')
            i = k + 1
        else:
            k = css.find('}', j)
            res.append(scope_block(css[i:k+1]))
            i = k + 1
    return '\n'.join(res)

scoped_css = scope_css(css)
body = open(SRC_BODY, encoding='utf-8').read().strip()
inner = f'<style>{scoped_css}</style>\n<div id="ezwrap">\n{body}\n</div>'

pat = re.compile(
    r'<div id="tab-4" class="tab-panel">\s*<div class="empty-state">\s*<h3>.*?</h3>\s*<p>.*?</p>\s*</div>\s*</div>',
    re.S)
for path in TARGETS:
    s = open(path, encoding='utf-8').read()
    m = pat.search(s)
    assert m, path
    new_panel = f'<div id="tab-4" class="tab-panel">\n{inner}\n    </div>'
    s = s[:m.start()] + new_panel + s[m.end():]
    # add missing tab-7 stub panel (button exists, panel didn't) so openTab() doesn't break
    if 'id="tab-7"' not in s:
        anchor = new_panel  # not used positionally; insert before closing of panels container
        stub = ('\n    <div id="tab-7" class="tab-panel">\n'
                '        <div class="empty-state">\n'
                '            <h3>7. Дисплей OLED и SPI/SD</h3>\n'
                '            <p>Вся информация по дисплею OLED и шине SPI — во вкладке <strong>«Общая распиновка»</strong>.</p>\n'
                '        </div>\n    </div>')
        k = s.find('<div id="tab-4"')
        # insert stub right after tab-4 panel: find its end by balance
        depth, i = 0, k
        while True:
            m2 = re.search(r'<div\b|</div>', s[i:])
            if not m2: break
            i += m2.end()
            if m2.group(0) == '</div>':
                depth -= 1
                if depth == 0: break
            else:
                depth += 1
        s = s[:i] + stub + s[i:]
    open(path, 'w', encoding='utf-8').write(s)
    print('patched', path, len(s))
