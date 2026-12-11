import sys

sys.stdout.reconfigure(encoding="utf-8")
p = r"E:\PCIe\PCIePlatform\samples\linux_smoke.c"
s = open(p, encoding="utf-8").read()

anchor = 'else if (!strcmp(t, "dmadiag")) t_dma_diag();'
if anchor not in s:
    print("ANCHOR NOT FOUND")
    raise SystemExit(1)

if "t_dma_big();" not in s:
    s = s.replace(anchor, anchor + '\n    else if (!strcmp(t, "dmabig")) t_dma_big();', 1)

s = s.replace(
    "all | version pio piow uart events evread dmaparam dmadiag dma upload updiag errors",
    "all | version pio piow uart events evread dmaparam dmadiag dmabig dma upload updiag errors",
)

open(p, "w", encoding="utf-8").write(s)
print("braces:", s.count("{"), s.count("}"))
print("dmabig_refs:", s.count("dmabig"))
print("has_call:", "t_dma_big();" in s)
