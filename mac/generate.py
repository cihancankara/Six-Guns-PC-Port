"""Emit sources into the private build directory. CMake owns compilation and linking."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tools"))
import aot_build, arc_flows, arc_image, static_image as si, static_targets as st
from translate_arc import LEAVES, LOCAL_LEAVES
from arc_image import write_if_changed as put
from optimizer import limit_switches


def target_table():
    head=['extern "C" {', 'void arc_set_image(size_t,uint64_t,uint64_t);']
    head += [f'void fn0_{pc:x}(Arm64Ctx*);' for pc in LOCAL_LEAVES]
    table=",".join(f"fn0_{pc:x}" for pc,*_ in LEAVES)
    return ("\n".join(head)+f"\n}}\nstatic constexpr Arc64Fn arcTargets[]={{{table}}};\n").encode()


def generate(out):
    data=arc_image.read_image()
    arc_image.check_image(data)
    out.mkdir(exist_ok=True,parents=True)
    # Isolate the MSVC cache from native build files.
    si.DEST=st.DEST=out
    si.SOURCES=st.SOURCES=out/"arc"/"generated"
    meta=arc_image.generate(si.SOURCES.parent,si.SHARDS,data)
    if meta["stubs"] or meta["unsupported"] or meta["key"]["image"]!=arc_image.IMAGE:
        raise ValueError("Incomplete source translation")
    body, header, _=aot_build.lower(data)
    body=body.replace(b"__forceinline",b"inline __attribute__((always_inline))")
    key=hashlib.sha256(body+header).hexdigest()
    put(out/"math.inc",header+f'namespace sg::aot {{inline constexpr char key[]="{key}";}}\n'.encode())
    put(out/"math.cpp",body)
    put(out/"arc_targets.inc",target_table())
    put(out/"arc_flows.inc",arc_flows.emit(data).encode())
    overrides=si.hooks()
    seen=bytearray((si.END-si.FIRST)//4)
    for i in range(si.PART_COUNT):
        text=si.supplement(data) if i==si.SHARDS else (si.SOURCES/f"lifted_{i:03d}.c").read_text()
        unit,spans,_=si.translate(i,text,overrides)
        put(out/f"static_{i:03d}.c",limit_switches(unit))
        put(out/f"static_{i:03d}.json",json.dumps({"spans":spans}).encode())
        for start,end in spans:
            seen[(start-si.FIRST)//4:(end-si.FIRST)//4]=bytes([1])*((end-start)//4)
        if i%8==0:print(f"Translated {i+1}/{si.PART_COUNT}",flush=True)
    if [si.FIRST+4*i for i,v in enumerate(seen) if not v]!=list(range(*si.LITERAL,4)):
        raise ValueError("Unexpected gaps in static translation")
    ids=range(si.PART_COUNT)
    install=['#include "static_abi.h"',*(f'void sg_part_{i}(SgFunction*);' for i in ids),
             'void sg_install(SgFunction* table){',*(f' sg_part_{i}(table);' for i in ids),'}']
    put(out/"install.c","\n".join(install).encode())
    st.emit(out/"static_targets.c",out/"static_leaves.c")


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("out",type=Path)
    generate(parser.parse_args().out.resolve())
