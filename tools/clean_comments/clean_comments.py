#!/usr/bin/env python3
"""clean_comments.py [--write] [--facts FILE] [files...]: shorten history-laden code comments.

Drops dates, reports, branch names, log paths and opt-out notes, and caps long comments; keeps the what and the why.
Code never changes: each file's tokens are compared before it is written. Without files: every tracked C / C++ / Rust /
Java / JS / TS / Python source, except third-party code, the installer's sources (an edit there forces an installer
release) and the crates hashed into output/fingerprint.json. --facts writes the dropped sentences that name addresses.

One-time tool: do not run it over main again, it would cut the comments that were repaired by hand after it ran.

Merging main into a branch made before the cleanup (26b0a1cd) and its repairs (afe66658), without comment conflicts:
    git merge 26b0a1cd~1                                 # the usual conflicts only
    git checkout origin/main -- tools/clean_comments
    python3 tools/clean_comments/clean_comments.py --write
    python3 tools/clean_comments/port_repairs.py
    git commit -am "Clean up comments"
    git merge -s ours afe66658
    git merge origin/main
"""
import re,os,sys,subprocess,fnmatch,json,collections,io,tokenize,textwrap
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from lex import lex,LANG
LANG=dict(LANG); LANG['.ts']='js'
MON=r'(?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sept?|Oct|Nov|Dec|October|November|December)'
D=r'(?:\b\d{1,2}(?:\s?[-/]\s?\d{1,2})?\s'+MON+r'\b(?:\s20\d\d)?|\b20\d\d-\d\d-\d\d\b|\b'+MON+r'\s20\d\d\b)'
DATE=re.compile(D)
PROT=re.compile(r'SPDX|[Cc]opyright|[Ll]icen[sc]e|GENERATED|[Gg]enerated by|NOLINT|clang-format|eslint|@ts-|[Ff]all\s?through|FALLTHROUGH|shortcut:|ponytail:|SAFETY|prettier|webpack|vite|https?://|TODO|FIXME|\bXXX\b|^\W*(?:BEGIN|END)\b|GPL|```|^\s*\*?\s*@\w+|noqa|type: ?ignore|pragma|pylint|coding[:=]|#!/|CLAUDE\.md',re.M)
BR=r'\b(?:branch(?:es)?|tree|worktree) (?:tt|qol|vb|rb|rbqa|fix|feat|ffa|online|spectator|tag|fighter|general|bartz|training|rollback|roster|claude)[\w/-]*'
JOUR=re.compile(D+r"|\b[Uu]ser(?:'s)?(?: rule| report| said| asked| request)|\b[Uu]ser: ?[\"']|\([Uu]ser[,:)]|^User:|\buser,? (?:\d|RP6|Deck|desktop)|PSPRECOMP_\w+=\d:? (?:= )?(?:the )?(?:old\b|off\.?$|as before|free as before|before\b)|"+BR+r"|\bBatch [a-z]+(?:-[a-z]+)?\b(?= \()|desk_logs|~/dissidia|\bnot reproduced\b|\b(?:reproduced|seen) (?:on|by|in) (?:the |a )?(?:run|log|rp6|RP6|Deck|host|desktop)|\bcommit [0-9a-f]{7,}|\b\w+_OLD\b|\b\w+_OLD=1|\brp6_\w+\d|\bplay-?test (?:round|report)|\bPR #\d+")
FACT=re.compile(r'0x[0-9A-Fa-f]{3,}|FUN_[0-9A-Fa-f]+|\+ ?0x[0-9A-Fa-f]+|\b0[89][0-9A-F]{6}\b|\b(?:bs|actor|mgr|panel|node)\s?\+\s?\w+')
WHY=re.compile(r"\b(?:must|never|only|because|otherwise|or else|so that|cannot|can't|does not|do not|don't|not a|deadlock\w*|crash\w*|unless|same on every|every machine|every copy)\b",re.I)
DANGLE=re.compile(r"^(?:It|Its|This|These|That|Those|They|So|Then|Hence|Thus|Now|Here|There|Otherwise|Both|The same|Same|Such|Also|But|And|He|Without it|With it|After that|Before)\b")
def strip_parens(t):
    def r(m):
        g=m.group(2)
        if JOUR.search(g) and (DATE.search(g) or not FACT.search(g)): return ''
        if re.fullmatch(r'(?:issue )?#\d+(?:,? ?#\d+)*',g): return ''
        return m.group(1)+'\1'+g+'\2'
    while True:
        n=re.sub(r'(\s*)\(([^()]*)\)',r,t)
        if n==t: return t.replace('\1','(').replace('\2',')')
        t=n
def sents(t): return [x.strip() for x in re.split(r'(?<=[.!?])\s+(?=[A-Z0-9`"\[(*_~])',t) if x.strip()]
SOFT,HARD=220,420
def shrink(t):
    t=strip_parens(t)
    t=re.sub(r'(^|(?<=[.;,:)]\s)|(?<=\s))'+D+r'\s*(?:\([^()]*\))?\s*:\s*','',t)
    t=re.sub(r'^[Rr]ound \d+: ','',t)
    drop=[];out=[];n=0;prev=cap=False
    for s in sents(t):
        if JOUR.search(s) or (prev and DANGLE.match(s)): drop.append(s);prev=True;continue
        key=bool(FACT.search(s) or WHY.search(s))
        if out and ((cap and not key) or n+len(s)>(HARD if key else SOFT)): drop.append(s);prev=cap=True;continue
        out.append(s);n+=len(s)+1;prev=False
    if not out and drop:
        s=re.sub(D+r'[,:]?\s*','',drop[0])
        if not JOUR.search(s) and 12<len(s)<HARD: out=[s];drop=drop[1:]
    r=' '.join(out)
    r=re.sub(r'\s+([,;)]|[.:](?=\s|$))',r'\1',r) if r!=t else r
    if r and r[0].islower() and t[:1].isupper(): r=r[0].upper()+r[1:]
    return re.sub(r'^[\s,;:.)]+','',r).strip(),drop
def norm(x): return re.sub(r'\s+',' ',x).strip()
ITEM=re.compile(r'^\s*(?:[-*•]\s|\d+[.)]\s|\+(?:0x)?\w+\s|\|)')
def process(lines,facts):
    """comment text lines (no markers) -> new lines, or None when nothing is to change."""
    if PROT.search('\n'.join(lines)): return None
    paras=[];cur=[]
    for l in lines:
        table=bool(re.search(r'\S {3,}\S',l)) or bool(re.match(r'^\s{4,}\S',l)) or bool(re.match(r'^[\W_]*$',l))
        head=bool(re.search(r'-{3,}|={3,}',l))
        if table or head:
            if cur: paras.append(('p',cur));cur=[]
            paras.append(('v',[l]))
        elif ITEM.match(l):
            if cur: paras.append(('p',cur))
            cur=[l]
        else: cur.append(l)
    if cur: paras.append(('p',cur))
    out=[];changed=False
    for k,p in paras:
        raw=norm(' '.join(p))
        if k=='v':
            if JOUR.search(raw):
                v=strip_parens(p[0].rstrip()); v=re.sub(D+r'\s*[:,]?\s*','',v)
                if v!=p[0].rstrip(): changed=True
                out.append(v.rstrip()); continue
            out.append(p[0]);continue
        new,dr=shrink(raw)
        if norm(new)==raw: out+=p;continue
        changed=True;facts+=[d for d in dr if FACT.search(d)]
        if new:
            ind=re.match(r'\s*',p[0]).group(0)
            out+=[(ind,new)]
    return out if changed else None
WIDTH=120
def wrap(lines,avail):
    o=[]
    for l in lines:
        if isinstance(l,tuple): o+=textwrap.wrap(l[1],max(40,avail),initial_indent=l[0],subsequent_indent=l[0]+('  ' if ITEM.match(l[1]) else ''),break_long_words=False,break_on_hyphens=False)
        else: o.append(l.rstrip())
    while o and not o[0].strip(): o.pop(0)
    while o and not o[-1].strip(): o.pop()
    return o
def do_group(out,marks,texts,col,trailing,facts):
    """emit line comments; returns True when removed entirely."""
    r=process(texts,facts)
    if r is None: return None
    if trailing and all(isinstance(x,tuple) for x in r) and len(texts)==1:
        s=' '.join(x[1] for x in r); return [s] if s else []
    return wrap(r,WIDTH-col-len(marks)-1)
def clean(src,lang,facts):
    T=lex(src,lang) if lang!='py' else lexpy(src)
    out=[];i=0
    def col():
        s=''.join(out[-3:]) if out else ''; k=''.join(out[-40:]); return len(k)-(k.rfind('\n')+1)
    def linehead():
        k=''.join(out[-40:]); return k[k.rfind('\n')+1:]
    while i<len(T):
        k,t=T[i]
        if k=='line' and not('\\\n' in t or t.endswith('\\')):
            c=col();head=linehead();trail=bool(head.strip())
            m=re.match(r'//[/!]?|#+',t).group(0);g=[t];j=i
            while j+2<len(T) and T[j+1][0]=='code' and T[j+2][0]=='line':
                w=re.fullmatch(r'\r?\n([ \t]*)',T[j+1][1]);n=T[j+2][1]
                if not w or len(w.group(1))!=c or re.match(r'//[/!]?|#+',n).group(0)!=m or n.endswith('\\'): break
                g.append(n);j+=2
            if '\r' in ''.join(g): out.append(t);i+=1;continue
            txt=[re.sub('^ ','',x[len(m):]) for x in g]
            r=do_group(out,m,txt,c,trail,facts)
            if r is None: out.append(src_join(T,i,j));i=j+1;continue
            i=j+1
            if r:
                pad=' '*c if not head.strip('\t ')=='' or '\t' not in head else head
                out.append(('\n'+pad).join((m+' '+x).rstrip() for x in r))
            elif trail: 
                # no comment left: drop the blanks before it
                while out and out[-1].strip(' \t')=='' : out.pop()
                out[-1]=out[-1].rstrip(' \t')
            else:
                s=out.pop() if out else '';out.append(s[:len(s.rstrip(' \t'))])
                if i<len(T) and T[i][0]=='code' and T[i][1].startswith('\n'): T[i]=('code',T[i][1][1:]);
                if T[i:i+1] and T[i]==('code',''): i+=1
            continue
        if k=='block' and '\\\n' not in t and '\r' not in t and not t.startswith('/*!') and len(t)>12:
            c=col();doc=t.startswith('/**');b=t[3:-2] if doc else t[2:-2]
            star=bool(re.search(r'\n\s*\*',b))
            ls=b.split('\n');ls=[re.sub(r'^\s*\*\s?','',x) if star and n else (x.lstrip() if n==0 else re.sub(r'^\s{0,%d}'%(c+3),'',x)) for n,x in enumerate(ls)]
            while ls and not ls[-1].strip(): ls.pop()
            while ls and not ls[0].strip(): ls.pop(0)
            r=process(ls,facts) if ls else None
            if r is not None:
                w=wrap(r,WIDTH-c-6);op='/**' if doc else '/*'
                nextnl=i+1>=len(T) or T[i+1][1].startswith('\n')
                if w: out.append(op+' '+('\n'+' '*c+(' * ' if star else '   ')).join(x for x in w).rstrip()+' */')
                elif nextnl and not linehead().strip():
                    s=out.pop() if out else '';out.append(s.rstrip(' \t'))
                    if i+1<len(T): T[i+1]=('code',T[i+1][1][1:])
                else: out.append(' ')
                i+=1;continue
        out.append(t);i+=1
    return ''.join(out)
def src_join(T,i,j): return ''.join(x for _,x in T[i:j+1])
def lexpy(src):
    off=[0]
    for l in src.split('\n'): off.append(off[-1]+len(l)+1)
    o=[];p=0
    for tk in tokenize.generate_tokens(io.StringIO(src,newline='').readline):
        if tk.type==tokenize.COMMENT:
            a=off[tk.start[0]-1]+tk.start[1];b=a+len(tk.string)
            if a>p:o.append(('code',src[p:a]))
            o.append(('code' if a==0 and tk.string.startswith('#!') else 'line',tk.string));p=b   # a #! line is code
    if p<len(src):o.append(('code',src[p:]))
    assert ''.join(x for _,x in o)==src
    return o
def codeonly(src,lang):
    if lang=='py':
        return [(t.type,t.string) for t in tokenize.generate_tokens(io.StringIO(src,newline='').readline) if t.type not in(tokenize.COMMENT,tokenize.NL)]
    s=[];
    for k,t in lex(src,lang):
        if k=='str': s.append('S'+t)
        elif k in('line','block'): s.append(' ')
        else: s.append(t)
    j='\x00'.join(x for x in s if x.startswith('S')) 
    return j,' '.join(''.join(' "" ' if x.startswith('S') and x[1:2] in '"\'`/R}' else x for x in s).split())
def main():
    a=sys.argv[1:];w='--write' in a;a=[x for x in a if x!='--write'];ff=None
    if '--facts' in a: q=a.index('--facts');ff=a[q+1];del a[q:q+2]
    top=subprocess.check_output(['git','rev-parse','--show-toplevel'],text=True).strip();os.chdir(top)
    c=json.load(open('psprecomp/release/components.json'))['installer']['sources']
    files=a or subprocess.check_output(['git','ls-files'],text=True).split('\n')
    HASHED=re.compile(r'psprecomp/crates/(?:psp-(?:emitter|decoder|ir|optimizer)/src/|psp-cli/src/(?:recompile|config|hle_entry_scanner)\.rs)')   # hashed into output/fingerprint.json
    tot=[0,0,0];F=[]
    for f in files:
        e=os.path.splitext(f)[1];lang='py' if e=='.py' else LANG.get(e)
        if not lang or re.search(r'third_party|vendor|vfpu_ppsspp|/glad/|/KHR/|clean_comments|\.min\.js',f): continue
        if HASHED.match(f): continue
        if any(fnmatch.fnmatch(f,'psprecomp/'+p) for p in c): continue
        s=open(f,encoding='utf8',errors='surrogateescape',newline='').read();facts=[]
        try:
            n=clean(s,lang,facts)
            if n==s: continue
            assert codeonly(n,lang)==codeonly(s,lang),'code changed'
        except Exception as x: print('SKIP',f,type(x).__name__,str(x)[:100]);continue
        tot[0]+=1;tot[1]+=len(s);tot[2]+=len(n);F+=[(f,x) for x in facts]
        if w: open(f,'w',encoding='utf8',errors='surrogateescape',newline='').write(n)
    print('files %d, %d -> %d bytes'%tuple(tot))
    if ff: json.dump(F,open(ff,'w'))
if __name__=='__main__': main()
