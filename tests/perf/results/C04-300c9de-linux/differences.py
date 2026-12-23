from pathlib import Path
from PIL import Image,ImageChops
from collections import Counter
base=Path("tests/perf/results/C03-fda0af5-linux/views")
root=Path(__file__).parent
for file in ["cards/edit.png","cards/livePreview.png","outline/livePreview.png"]:
 a=Image.open(base/file).convert("RGB")
 b=Image.open(root/"views"/file).convert("RGB")
 diff=ImageChops.difference(a,b)
 print(file,diff.getbbox(),sum(c!=(0,0,0) for c in diff.getdata()))
 print([(i,j) for i,j in Counter(y//10 for y in range(a.height) for x in range(a.width) if diff.getpixel((x,y))!=(0,0,0)).items()][:28])
for file in sorted((root/"verify").glob("*/*.png")):
 if 'view' in file.stem: continue
 if file.stem=="glyph0":continue
 old=Image.open(root/"before"/file.parent.name/file.name).convert("RGBA")
 new=Image.open(file).convert("RGBA")
 assert old.size==new.size
 assert new.tobytes()==Image.open(root/"check"/file.parent.name/file.name).convert("RGBA").tobytes()
 print(file.parent.name,file.name,new.size,sum(a!=b for a,b in zip(old.getdata(),new.getdata())))
