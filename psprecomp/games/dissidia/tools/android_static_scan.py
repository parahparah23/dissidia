#!/usr/bin/env python3
"""TV static on a phone's HUD (Pixel 10, 28 Dec): counts the frames of a screen recording in which the mini map, the network notice or the NEXT panels suddenly
turn black in blocks while the rest of the picture does not. Film an online fight with `adb shell screenrecord --bit-rate 24000000`; the areas are those of the
Pixel 10 Pro Fold's outer screen (2364x1080, online layout, map on the left): crop and R below for another one. Look at a hit before believing it.
  python3 tools/android_static_scan.py VIDEO.mp4 ..."""
import subprocess,sys,numpy as np
W,H=600,338
R={'map':(.02,.10,.17,.36),'pill':(.38,.005,.62,.055),'next':(.86,.15,.99,.23)}
for v in sys.argv[1:]:
    p=subprocess.Popen(['nice','ffmpeg','-v','quiet','-i',v,'-vf','crop=1908:1076:228:536,scale=%d:%d:flags=neighbor'%(W,H),'-fps_mode','passthrough','-f','rawvideo','-pix_fmt','rgb24','-'],stdout=subprocess.PIPE)
    n=0;hit=[];last=None
    while True:
        b=p.stdout.read(W*H*3)
        if len(b)<W*H*3: break
        a=np.frombuffer(b,np.uint8).reshape(H,W,3).max(2); d=a<4
        if last is not None:
            nd=d&~last; al=float(nd.mean())
            best=max(((float(nd[int(y0*H):int(y1*H),int(x0*W):int(x1*W)].mean()),k) for k,(x0,y0,x1,y1) in R.items()))
            if best[0]>.12 and al<.06: hit.append((n,best[1],round(best[0],2)))
        last=d; n+=1
    print(v,'frames',n,'STATIC',len(hit),hit[:10])
