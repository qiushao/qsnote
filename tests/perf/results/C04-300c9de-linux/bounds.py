from PIL import Image
from pathlib import Path
from collections import Counter
from itertools import groupby
import sys
for path in sorted(Path(sys.argv[1]).glob('*0.png')):
 if path.stem.startswith(('session','changed','fallback')):continue
 im=Image.open(path).convert("RGBA")
 top=Counter(im.getdata()).most_common(7)
 print(path.stem,im.size,top[:4])
 def spans(data):
  return [(group[0]/2,(group[-1]+1)/2) for key, seq in groupby(range(len(data)), lambda i:data[i]) if key and (group:=list(seq))]
 for x,y in ([(0,20),(20,im.width//2)] if path.stem.startswith('toc') else [(22,im.width//2)] if path.stem.startswith(('alert','github')) else [(0,33),(45,im.width//2)]):
  pix=im.load()
  def test(i,j):
   p=pix[i,j]
   return p[3]>70 and (path.stem not in ['alert0','github0'] or p!=top[0][0])
  for a,b in spans([any(test(i,j) for i in range(x*2,y*2)) for j in range(im.height)]):
   xx=spans([any(test(i,j) for j in range(int(a*2),int(b*2))) for i in range(x*2,y*2)])
   print(a,b,xx[0][0]+x,xx[-1][-1]+x)
