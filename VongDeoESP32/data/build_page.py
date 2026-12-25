# Run after editing index.html. Only the Python standard library is used.
from pathlib import Path
import gzip
d=Path(__file__).resolve().parent
raw=(d/'index.html').read_bytes()
data=gzip.compress(raw,compresslevel=9,mtime=0)
dest=d.parent/'dashboard_page.h'
with dest.open('w',encoding='ascii') as f:
    f.write('#pragma once\n// Generated from data/index.html by data/build_page.py\nstatic const unsigned char pageGzip[]={\n')
    for i in range(0,len(data),24):
        f.write(','.join(str(b) for b in data[i:i+24])+',\n')
    f.write('};\n')
print(len(raw),'bytes, gzip',len(data))
