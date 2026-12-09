"""One-off: copy the Q65 Fortran/C pipeline into lib/dub with q65->dub renaming.
The copies are then edited by hand for the DUB frame; Q65 itself is left untouched."""
import re
from pathlib import Path
LIB = Path(__file__).resolve().parents[2]
FILES = {
    "qra/q65/q65.f90": "dub.f90", "qra/q65/q65_workspace.f90": "dub_workspace.f90",
    "qra/q65/q65_loops.f90": "dub_loops.f90", "qra/q65/q65_ap.f90": "dub_ap.f90",
    "qra/q65/q65_set_list.f90": "dub_set_list.f90", "qra/q65/q65_set_list2.f90": "dub_set_list2.f90",
    "qra/q65/q65_callers.F90": "dub_callers.F90", "qra/q65/genq65.f90": "gendub.f90",
    "qra/q65/q65sim.f90": "dubsim.f90", "q65_decode.f90": "dub_decode.f90",
    "q65_codec.f90": "dub_codec.f90", "q65_host_support.f90": "dub_host_support.f90",
    "spec64.f90": "dub_spec64.f90",
}
def ren(m):
    s = m.group(0)
    return "DUB" if s == "Q65" else "dub" if s == "q65" else "Dub"
for src, dst in FILES.items():
    t = (LIB / src).read_text(encoding="utf-8", errors="replace")
    t = re.sub(r"q65", ren, t, flags=re.I)
    t = re.sub(r"\bspec64\b", "dub_spec64", t)
    (LIB / "dub" / dst).write_text(t, encoding="utf-8", newline="\n")
c = (LIB / "qra/q65/q65_subs.c").read_text()
for a, b in (("q65_codec_", "dub_codec_"), ("q65_enc_", "dub_enc_"), ("q65_intrinsics_ff_", "dub_intrinsics_ff_"),
             ("q65_dec_fullaplist_", "dub_dec_fullaplist_"), ("q65_dec_(", "dub_dec_("),
             ("qra15_65_64_irr_e23", "dub15_65_64"), ("Q65 codec", "DUB codec")):
    c = c.replace(a, b)
c = c.replace("dub_codec_ds", "q65_codec_ds")
(LIB / "dub" / "dub_subs.c").write_text(c, newline="\n")
print("cloned", len(FILES) + 1, "files")
