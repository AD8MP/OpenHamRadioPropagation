# Converts the help dialogs of the three original programs into OHRP's help markup.
#  @@ Program | Section    starts a page
#  ## / ###                headings
#  - text / 1. text        list items
#  =: term                 definition term (followed by :: definition)
#  | a | b |               table row (first row of a table is the header, marked |!)
#  plain lines             paragraphs.  Inline: **bold**, [text](url)
import html.parser, re, sys

class P(html.parser.HTMLParser):
    def __init__(s):
        super().__init__(convert_charrefs=True)
        s.out=[]; s.cur=None; s.lists=[]; s.row=None; s.cell=None; s.firstrow=False; s.href=None; s.skip=0
    def flush(s):
        if s.cur is not None:
            kind,txt=s.cur; t=re.sub(r'\s+',' ',txt).strip()
            t=t.replace('** **',' ').replace('****','')
            if t: s.out.append(kind+t)
            s.cur=None
    def start(s,k): s.flush(); s.cur=[k,'']
    def handle_starttag(s,tag,a):
        a=dict(a)
        if tag in('script','style','button','svg','nav'): s.skip+=1; return
        if s.skip: return
        if tag=='h2': s.start('## ')
        elif tag in('h3','h4'): s.start('### ')
        elif tag=='p': s.start('')
        elif tag=='ul': s.flush(); s.lists.append(['-',0])
        elif tag=='ol': s.flush(); s.lists.append(['1',0])
        elif tag=='li':
            L=s.lists[-1] if s.lists else ['-',0]; L[1]+=1
            s.start('- ' if L[0]=='-' else f'{L[1]}. ')
        elif tag=='dt': s.start('=: ')
        elif tag=='dd': s.start(':: ')
        elif tag=='table': s.flush(); s.firstrow=True
        elif tag=='tr': s.flush(); s.row=[]; s.hasth=False
        elif tag in('td','th'):
            s.cell=''
            if tag=='th': s.hasth=True
        elif tag in('b','strong'): s.add('**')
        elif tag=='sup': s.add('^')
        elif tag=='br': s.add(' ')
        elif tag=='a' and a.get('href','').startswith('http'): s.href=a['href']; s.add('[')
    def handle_endtag(s,tag):
        if tag in('script','style','button','svg','nav'): s.skip=max(0,s.skip-1); return
        if s.skip: return
        if tag in('h2','h3','h4','p','li','dt','dd'): s.flush()
        elif tag in('ul','ol'): s.flush(); s.lists and s.lists.pop()
        elif tag in('td','th'):
            if s.row is not None: s.row.append(re.sub(r'\s+',' ',s.cell or '').strip())
            s.cell=None
        elif tag=='tr':
            if s.row: s.out.append(('|! ' if s.hasth else '| ')+' | '.join(s.row)+' |')
            s.firstrow=False; s.row=None
        elif tag in('b','strong'): s.add('**')
        elif tag=='a' and s.href: s.add(f']({s.href})'); s.href=None
    def add(s,t):
        if s.cell is not None: s.cell+=t.replace('**','')
        elif s.cur is not None: s.cur[1]+=t
        elif t.strip(' '): s.start(''); s.cur[1]+=t
    def handle_data(s,d):
        if s.skip: return
        if s.cell is not None: s.cell+=d; return
        if s.cur is None:
            if not d.strip(): return
            s.start('')
        s.cur[1]+=d

def conv(src):
    p=P(); p.feed(src); p.flush(); return p.out

def between(text,a,b):
    i=text.index(a); j=text.index(b,i); return text[i:j]

out=[]
root=sys.argv[1]
hf=open(root+'/HFProp/source/web/index.html',encoding='utf-8').read().replace('\r\n','\n')
names={'calc':'Calculations & sources','terms':'Fields & terminology','use':'How to use','duct':'Ionospheric ducting','about':'About'}
order=['use','terms','calc','duct','about']
for k in order:
    a=hf.index('id="ht-'+k+'">'); a=hf.index('>',a)+1
    b=min([x for x in (hf.find('<!-- ====',a), hf.find('\n</div>\n\n  </div>',a)) if x>0])
    body=hf[a:b]
    out.append(f'@@ Sky wave | {names[k]}'); out+=conv(body)
gw=open(root+'/HFGroundwave/src/web/index.html',encoding='utf-8').read().replace('\r\n','\n')
body=between(gw,'<div class="hbody">','</dialog>')
parts=re.split(r'<h3 id="(h-[a-z]+)">',body)
for i in range(1,len(parts),2):
    title=re.match(r'([^<]*)</h3>',parts[i+1]).group(1)
    out.append(f'@@ Ground wave | {title}'); out+=conv(parts[i+1].split('</h3>',1)[1])
lo=open(root+'/LineofSight/source/LineofSight.html',encoding='utf-8').read().replace('\r\n','\n')
body=between(lo,'<div class="gbody"','</dialog>')
body=body.split('>',1)[1]
parts=re.split(r'<h3 id="(g-[a-z]+)">',body)
for i in range(1,len(parts),2):
    title=re.match(r'([^<]*)</h3>',parts[i+1]).group(1)
    out.append(f'@@ Line of sight | {title}'); out+=conv(parts[i+1].split('</h3>',1)[1])
txt='\n'.join(out)+'\n'
txt=txt.replace("You can also press **Map** and then click the map, or press **GPS** to use this computer's location.","You can also press **Map** and then click the map.")
txt=re.sub(r'\| Software \|.*\|','| Software | Open Ham Radio Propagation: [Dear ImGui](https://github.com/ocornut/imgui), [GLFW](https://www.glfw.org/), stb_image, nlohmann/json, DejaVu fonts |',txt)
sys.stdout.write(txt)
