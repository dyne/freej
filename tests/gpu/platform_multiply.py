#!/usr/bin/env python3
"""Compile the actual HLSL helper arithmetic as C++ against a uint64 oracle."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
repo = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(repo / 'tools/gpu'))
import portable_shaders as portable

text = (repo / 'src/gpu/shaders/editor.frag.hlsl').read_text()
assert text.startswith(portable.UMUL)
helper = portable.UMUL.replace('out uint high', 'uint& high').replace('out uint low', 'uint& low')
harness = r'''
int main() {
    uint values[]={0,1,2,32767,32768,65534,65535,65536,65537,
                   0x7fffffff,0x80000000,0xffff0000,0xfffffffe,0xffffffff};
    unsigned count=0;
    auto check=[&](uint a,uint b) {
        uint high=0,low=0; umulExtended(a,b,high,low);
        uint64_t expected=uint64_t(a)*b;
        if (high != uint(expected>>32) || low != uint(expected)) std::abort();
        ++count;
    };
    for(uint a:values) for(uint b:values) check(a,b);
    std::mt19937 random(0x46524a);
    for(int i=0;i<100000;++i) check(random(),random());
    std::printf("gpu-platforms-multiply: %u exact carry controls passed\n", count);
}
'''
with tempfile.TemporaryDirectory(prefix='freej-hlsl-multiply-') as tmp:
    root = Path(tmp)
    (root / 'helper.cpp').write_text('#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\n#include <random>\nusing uint=uint32_t;\n' + helper + harness)
    command = [sys.argv[1], '-std=c++20', '-O2', str(root / 'helper.cpp'), '-o', str(root / 'helper')]
    if shutil.which('ccache'):
        command.insert(0, shutil.which('ccache'))
    subprocess.run(command, check=True)
    subprocess.run([root / 'helper'], check=True)
