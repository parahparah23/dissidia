"""lex(src, lang) -> [(kind, text)] with kind 'code' | 'line' | 'block' | 'str'; ''.join(text) == src."""
import re
PRE = set('(,=:[!&|?{};+-*%~^<>\n')
KW = re.compile(r'(?:^|[^\w$.])(return|typeof|case|in|of|delete|void|throw|new|else|do)$')
def lex(s, lang):
    out=[]; i=0; n=len(s); st=0
    def flush(j):
        if j>st: out.append(('code', s[st:j]))
    tmpl=[]   # js: brace depth per open template
    while i<n:
        c=s[i]; two=s[i:i+2]
        if two=='//':
            flush(i); j=i
            while True:
                k=s.find('\n', j)
                if k<0: k=n; break
                if lang=='c' and s[k-1]=='\\': j=k+1; continue
                break
            out.append(('line', s[i:k])); i=st=k; continue
        if two=='/*':
            flush(i)
            if lang=='rs':
                d=0;j=i
                while j<n:
                    if s[j:j+2]=='/*': d+=1;j+=2
                    elif s[j:j+2]=='*/':
                        d-=1;j+=2
                        if d==0: break
                    else: j+=1
            else:
                j=s.find('*/', i+2); assert j>=0; j+=2
            out.append(('block', s[i:j])); i=st=j; continue
        j=None
        if lang=='c' and c=='"' and re.search(r'(?:^|[^\w])(?:u8|u|U|L)?R$', s[max(0,i-4):i]):
            m=re.compile(r'"([^()\\ \n]*)\(').match(s,i); e=')'+m.group(1)+'"'; j=s.index(e,i)+len(e)
        elif lang=='java' and s.startswith('"""',i): j=s.index('"""',i+3)+3
        elif lang=='rs' and c=='"' and re.search(r'(?:^|[^\w])b?r#*$', s[max(0,i-12):i]):
            h=re.search(r'#*$', s[max(0,i-12):i]).group(0); j=s.index('"'+h,i+1)+1+len(h)
        elif c=='"' or (c=="'" and lang!='rs'):
            if c=="'" and lang=='c' and i and re.search(r'(?:^|[^\w])\d[\w\']*$', s[max(0,i-24):i]): i+=1; continue   # digit separator
            j=i+1
            while s[j]!=c: j+=2 if s[j]=='\\' else 1
            j+=1
        elif c=="'" and lang=='rs':
            m=re.compile(r"'(?:\\(?:x..|u\{[^}]*\}|.)|[^\\'])'").match(s,i)
            if m: j=m.end()
            else: i+=1; continue
        elif lang=='js' and (c=='`' or (c=='}' and tmpl and tmpl[-1]==0)):
            if c=='}': tmpl.pop()
            j=i+1
            while True:
                if s[j]=='\\': j+=2; continue
                if s[j]=='`': j+=1; break
                if s[j:j+2]=='${': j+=2; tmpl.append(0); break
                j+=1
        elif lang=='js' and c=='{' and tmpl: tmpl[-1]+=1
        elif lang=='js' and c=='}' and tmpl: tmpl[-1]-=1
        elif lang=='js' and c=='/':
            p=(''.join(t for k,t in out[-6:] if k in('code','str'))+s[st:i]).rstrip()
            if not p or p[-1] in PRE or KW.search(p[-12:]):
                j=i+1; cl=False
                while cl or s[j]!='/':
                    if s[j]=='\\': j+=1
                    elif s[j]=='[': cl=True
                    elif s[j]==']': cl=False
                    assert s[j]!='\n', ('regex', s[i:i+80])
                    j+=1
                j+=1
        if j is not None:
            flush(i); out.append(('str', s[i:j])); i=st=j; continue
        i+=1
    flush(n)
    assert ''.join(t for _,t in out)==s
    return out
LANG={'.c':'c','.cc':'c','.cpp':'c','.h':'c','.hpp':'c','.rs':'rs','.js':'js','.mjs':'js','.java':'java'}
