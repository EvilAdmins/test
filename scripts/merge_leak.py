# Merge leak pinout html into tab-6 of the pinout page (both repos), with scoped styles.
import re

SRC_BODY = '/tmp/leak_body.html'
SRC_CSS = '/tmp/leak_style.css'
WRAP = 'leakwrap'
WRAP_CSS = f'#{WRAP}'
TARGETS = [
    '/home/z/my-project/test_repo/docs/raspinovka-esp32-s3.html',
    '/home/z/my-project/repo-ui/pinout.html',
]

css = open(SRC_CSS, encoding='utf-8').read()
css = re.sub(r'/\*.*?\*/', '', css, flags=re.S)  # strip comments first

def scope_block(block):
    # block: "sel1, sel2 { props }" -> each selector prefixed, except :root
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
    # split into top-level rules, keep @media wrappers, scope inner selectors
    res, i = [], 0
    while i < len(css):
        j = css.find('{', i)
        if j == -1:
            break
        head = css[i:j]
        hs = head.strip()
        if hs.startswith('@media'):
            # find matching closing brace for media block
            depth, k = 0, j
            while k < len(css):
                if css[k] == '{': depth += 1
                elif css[k] == '}':
                    depth -= 1
                    if depth == 0: break
                k += 1
            inner = css[j+1:k]
            scoped = scope_css(inner)
            res.append(f'{hs}{{' + scoped + '}')
            i = k + 1
        else:
            k = css.find('}', j)
            res.append(scope_block(css[i:k+1]))
            i = k + 1
    return '\n'.join(res)

scoped_css = scope_css(css)

body = open(SRC_BODY, encoding='utf-8').read().strip()
# drop uploaded page-level h1/sub/footer wrappers if present, keep everything
inner = f'<style>{scoped_css}</style>\n<div id="{WRAP}">\n{body}\n</div>'

for path in TARGETS:
    s = open(path, encoding='utf-8').read()
    pat = re.compile(r'(<div id="tab-6" class="tab-panel">\s*<div class="empty-state">.*?</div>\s*</div>\s*</div>)', re.S)
    m = pat.search(s)
    assert m, path
    # verify: the matched block is tab-6 panel content (empty-state inside tab-6)
    new_panel = f'<div id="tab-6" class="tab-panel">\n{inner}\n    </div>'
    s = s[:m.start()] + new_panel + s[m.end():]
    open(path, 'w', encoding='utf-8').write(s)
    print('patched', path, len(s))
