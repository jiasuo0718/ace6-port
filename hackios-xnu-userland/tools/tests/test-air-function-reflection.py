#!/usr/bin/env python3
"""Reflection of [[stitchable]] functions from air.stitching_info (air_function_reflection.c).

Compiles a Metal source with one argument of each kind the Metal frontend describes, reads the
module with the production parser on the host and checks the MTLDataType, texture, pointer and
struct layout it reports. Needs Xcode's metal compiler and the Mesa tree the arm64e build uses
(util/ralloc.c and the generated headers); MESA_SRC and MESA_BUILD override its locations. Exits 0 with SKIP when either is
missing.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
AIR = ROOT / "tools/mesa/air"
MESA = Path(os.environ.get("MESA_SRC", ROOT.parent / "hackios-xnu-kernel/out/ios26-resume/mesa-arm64e/mesa-26.2.5"))
# nir_opcodes.h and the other generated headers air_module.h reaches
GENERATED = Path(os.environ.get("MESA_BUILD", MESA.parent / "build"))

SHADER = r"""
#include <metal_stdlib>
using namespace metal;
struct Inner { float2 a; int b; };
struct Outer { Inner i; float c[3]; };
[[stitchable]] float4 shapes(float2x3 m23, half3x2 h32, int3 i3, char c, uchar uc, short s, long l,
    ulong ul, bool2 b2, texture2d<float, access::read> t2r, texture2d<half, access::read_write> t2rw,
    depth2d<float> d2, texture2d_array<int> t2a, texture3d<uint> t3, texturecube<float> tc,
    texture1d<float> t1, texture2d_ms<float> tms, sampler smp, device float *dp,
    constant float4 *cp, Outer o, const thread float &ref)
{
    return float4(m23[0].x, h32[0].x, i3.x + c + uc + s + l + ul, b2.x) + t2r.read(uint2(0)) +
        float4(t2rw.read(uint2(0))) + d2.read(uint2(0)) + tc.sample(smp, float3(0)) +
        t1.sample(smp, 0.5) + tms.read(uint2(0), 0) + dp[0] + cp[0] + o.i.a.x + o.c[1] + ref +
        float(t2a.read(uint2(0), 0).x) + float(t3.read(uint3(0)).x);
}
[[stitchable]] void nothing(float x, device float *p) { p[0] = x; }
"""

HARNESS = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "air_reflection.h"
#include "util/ralloc.h"

size_t u_printf_length(const char *fmt, va_list untouched)
{
   va_list args;
   va_copy(args, untouched);
   int n = vsnprintf(NULL, 0, fmt, args);
   va_end(args);
   return n;
}

static void show(const char *path, const struct rwa_reflection_type *t)
{
   printf("%s dt=%u size=%u", path, t->data_type, t->data_size);
   if (t->name) printf(" name=%s", t->name);
   if (t->data_type == 58)
      printf(" tex=%u data=%u depth=%u access=%u", t->texture_type, t->texture_data_type,
             t->depth_texture, t->access);
   if (t->data_type == 60) printf(" constant=%u access=%u", t->constant_buffer, t->access);
   if (t->data_type == 2) printf(" length=%u stride=%u", t->array_length, t->array_stride);
   printf("\n");
   char sub[256];
   for (unsigned i = 0; i < t->member_count; i++) {
      snprintf(sub, sizeof(sub), "%s.%s@%u", path, t->members[i].name, t->members[i].offset);
      show(sub, t->members[i].type);
   }
   if (t->element) {
      snprintf(sub, sizeof(sub), "%s[]", path);
      show(sub, t->element);
   }
}

int main(int argc, char **argv)
{
   FILE *f = fopen(argv[1], "rb");
   fseek(f, 0, SEEK_END);
   long n = ftell(f);
   fseek(f, 0, SEEK_SET);
   void *buf = malloc(n);
   if (fread(buf, 1, n, f) != (size_t)n) return 2;
   fclose(f);
   for (int a = 2; a < argc; a++) {
      void *ctx = ralloc_context(NULL);
      const char *error = NULL;
      struct rwa_function_reflection *r = air_function_reflect(ctx, buf, n, argv[a], &error);
      if (!r) { printf("%s error %s\n", argv[a], error); continue; }
      char path[256];
      snprintf(path, sizeof(path), "%s:return", argv[a]);
      if (r->return_type) show(path, r->return_type); else printf("%s void\n", path);
      for (unsigned i = 0; i < r->argument_count; i++) {
         snprintf(path, sizeof(path), "%s:%s", argv[a], r->argument_names[i]);
         show(path, r->argument_types[i]);
      }
      ralloc_free(ctx);
   }
   return 0;
}
"""

EXPECT = [
    "shapes:return dt=6 size=16 name=float4",
    "shapes:m23 dt=8 size=32 name=float2x3",
    "shapes:h32 dt=23 size=12 name=half3x2",
    "shapes:i3 dt=31 size=16 name=int3",
    "shapes:c dt=45 size=1 name=char",
    "shapes:uc dt=49 size=1 name=uchar",
    "shapes:s dt=37 size=2 name=short",
    "shapes:l dt=81 size=8 name=long",
    "shapes:ul dt=85 size=8 name=ulong",
    "shapes:b2 dt=54 size=2 name=bool2",
    "shapes:t2r dt=58 size=8 tex=2 data=3 depth=0 access=0",
    "shapes:t2rw dt=58 size=8 tex=2 data=16 depth=0 access=1",
    "shapes:d2 dt=58 size=8 tex=2 data=3 depth=1 access=0",
    "shapes:t2a dt=58 size=8 tex=3 data=29 depth=0 access=0",
    "shapes:t3 dt=58 size=8 tex=7 data=33 depth=0 access=0",
    "shapes:tc dt=58 size=8 tex=5 data=3 depth=0 access=0",
    "shapes:t1 dt=58 size=8 tex=0 data=3 depth=0 access=0",
    "shapes:tms dt=58 size=8 tex=4 data=3 depth=0 access=0",
    "shapes:smp dt=59 size=8",
    "shapes:dp dt=60 size=8 constant=0 access=1",
    "shapes:dp[] dt=3 size=4 name=float",
    "shapes:cp dt=60 size=8 constant=1 access=0",
    "shapes:cp[] dt=6 size=16 name=float4",
    "shapes:o dt=1 size=32 name=Outer",
    "shapes:o.i@0 dt=1 size=16 name=Inner",
    "shapes:o.i@0.a@0 dt=4 size=8 name=float2",
    "shapes:o.i@0.b@8 dt=29 size=4 name=int",
    "shapes:o.c@16 dt=2 size=12 length=3 stride=4",
    "shapes:o.c@16[] dt=3 size=4 name=float",
    "shapes:ref dt=60 size=8 constant=0 access=1",
    "shapes:ref[] dt=3 size=4 name=float",
    "nothing:return void",
    "nothing:x dt=3 size=4 name=float",
    "nothing:p dt=60 size=8 constant=0 access=1",
    "nothing:p[] dt=3 size=4 name=float",
    "missing error reflection: missing has no air.visible entry with air.stitching_info",
]


def main():
    metal = shutil.which("xcrun") and subprocess.run(
        ["xcrun", "-sdk", "iphoneos", "-f", "metal"], capture_output=True, text=True).returncode == 0
    if not metal or not (MESA / "src/util/ralloc.c").is_file() or not (GENERATED / "src").is_dir():
        print("SKIP: needs xcrun metal and the Mesa tree (MESA_SRC)")
        return 0
    with tempfile.TemporaryDirectory(prefix="air-function-reflection-") as tmp:
        tmp = Path(tmp)
        (tmp / "shapes.metal").write_text(SHADER)
        (tmp / "harness.c").write_text(HARNESS)
        subprocess.run(["xcrun", "-sdk", "iphoneos", "metal", "-std=metal3.2", "-c",
                        tmp / "shapes.metal", "-o", tmp / "shapes.air"], check=True)
        subprocess.run(["clang", "-O1", "-g", "-w", "-DHAVE_PTHREAD", "-DHAVE_STRUCT_TIMESPEC", f"-I{AIR}", f"-I{MESA}/include", f"-I{MESA}/src",
                        f"-I{MESA}/src/util", f"-I{MESA}/src/compiler", f"-I{MESA}/src/compiler/nir",
                        f"-I{GENERATED}/src", f"-I{GENERATED}/src/compiler/nir",
                        tmp / "harness.c", AIR / "air_function_reflection.c", AIR / "air_module.c",
                        AIR / "air_bitcode.c", AIR / "air_layout.c", MESA / "src/util/ralloc.c",
                        "-o", tmp / "harness"], check=True)
        out = subprocess.run([tmp / "harness", tmp / "shapes.air", "shapes", "nothing", "missing"],
                             capture_output=True, text=True, check=True).stdout.splitlines()
    failed = [line for line in EXPECT if line not in out]
    extra = [line for line in out if line not in EXPECT]
    for line in failed:
        print("missing:", line)
    for line in extra:
        print("unexpected:", line)
    print(f"{len(EXPECT) - len(failed)}/{len(EXPECT)} lines match")
    return 1 if failed or extra else 0


if __name__ == "__main__":
    sys.exit(main())
