#!/usr/bin/env python3
"""port_repairs.py: apply the comment repairs of commit afe66658 to a branch cleaned with clean_comments.py --write.

Every repaired comment that is still unchanged on the branch gets main's text; the others are counted and left alone.
Code is compared before each file is written. See clean_comments.py for the whole merge recipe.
"""
import os,re,subprocess,sys
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import clean_comments as C
git=lambda *a:subprocess.run(['git',*a],capture_output=True,check=True).stdout.decode('utf8','surrogateescape')
def find(L,old,near):
    c=[k for k in range(len(L)-len(old)+1) if L[k:k+len(old)]==old]
    return min(c,key=lambda k:abs(k-near)) if c else None
def main():
    os.chdir(git('rev-parse','--show-toplevel').strip())
    done=left=0
    for part in re.split(r'(?m)^(?=diff --git )',git('diff','-U0','26b0a1cd','afe66658','--','.',':!tools/clean_comments'))[1:]:
        f=re.search(r'(?m)^\+\+\+ b/(.*)$',part)[1]
        if not os.path.exists(f): continue
        src=open(f,encoding='utf8',errors='surrogateescape',newline='').read();L=src.split('\n');shift=0
        base=git('show','26b0a1cd:'+f);same=src==base;base=base.split('\n')
        if same:   # untouched on this branch: main's file as it is
            open(f,'w',encoding='utf8',errors='surrogateescape',newline='').write(git('show','afe66658:'+f));done+=part.count('\n@@ ');continue
        for m in re.finditer(r'(?ms)^@@ -(\d+)(?:,(\d+))? \+\S+ @@[^\n]*\n(.*?)(?=^@@ |\Z)',part):
            at=int(m[1]);n=int(m[2] or 1);body=m[3].split('\n')
            old=[x[1:] for x in body if x.startswith('-')];new=[x[1:] for x in body if x.startswith('+')]
            if n: k=find(L,old,at-1+shift)
            else:   # pure insertion: placed after the same line(s) as on main
                ctx=base[max(0,at-2):at];k=find(L,ctx,at-len(ctx)+shift);k=None if k is None else k+len(ctx)
            if k is None: left+=1;continue
            L[k:k+n]=new;shift=k+len(new)-(at-1+n if n else at);done+=1
        out='\n'.join(L);e=os.path.splitext(f)[1];lang='py' if e=='.py' else C.LANG.get(e)
        if out==src: continue
        if lang and C.codeonly(out,lang)!=C.codeonly(src,lang): print('SKIP',f,'code would change');continue
        open(f,'w',encoding='utf8',errors='surrogateescape',newline='').write(out)
    print('repairs applied %d, comment changed on this branch %d'%(done,left))
if __name__=='__main__': main()
