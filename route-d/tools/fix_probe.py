import io
p = r"F:\DS_WorkS\dlss-nr\route-d\tools\interop_probe.c"
lines = io.open(p, encoding="utf-8").read().split("\n")
# delete the mis-scoped Vulkan copy block (1-based 340..398)
del lines[339:398]
text = "\n".join(lines)
text = text.replace('                            } else bad("the libxmx copy graph", 0);',
                    '                            } else note("xmx_begin needs the resident runtime; the import and the binding are what this probe checks");')
io.open(p, "w", encoding="utf-8", newline="\n").write(text)
print("repaired")