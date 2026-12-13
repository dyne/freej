"""Create practical local inputs for the same finite Windows/Linux show."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import zlib

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--ffmpeg',default='ffmpeg')
    parser.add_argument('--size',default='640x360')
    args=parser.parse_args()
    width,height=map(int,args.size.split('x'))
    if min(width,height)<8 or max(width,height)>2048 or width%8 or height%8:
        parser.error('dimensions must be multiples of eight in [8, 2048]')
    root=args.output.resolve();root.mkdir(parents=True,exist_ok=True)
    for name,color,tone in [('base é','0x285078',440),('second 日本','0xc08040',1000)]:
        subprocess.run([args.ffmpeg,'-v','error','-y','-f','lavfi','-i',f'color=c={color}:s={width}x{height}:r=25:d=16',
            '-f','lavfi','-i',f'sine=frequency={tone}:sample_rate=48000:duration=16',
            '-c:v','ffv1','-pix_fmt','bgr0','-c:a','pcm_s16le',str(root/(name+'.mkv'))],check=True)
    pixels=bytes(component for y in range(height) for x in range(width)
                 for component in (20,200,60,(0,128,255)[min(2,x*3//width)]))
    def chunk(kind,data):
        return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data))
    rows=b''.join(b'\0'+pixels[y*width*4:(y+1)*width*4] for y in range(height))
    (root/'overlay é.png').write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,height,8,6,0,0,0))+
        chunk(b'IDAT',zlib.compress(rows,9))+chunk(b'IEND',b''))
    shutil.copyfile(Path(__file__).with_name('show.js'),root/'show.js')
    print(json.dumps(dict(directory=str(root),width=width,height=height,script='show.js')))

if __name__=='__main__':
    main()
