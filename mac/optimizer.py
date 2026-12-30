"""Keep compilation of the largest dispatch switches bounded on Intel Macs."""
def limit_switches(data):
    marker=b"static uint64_t run_"
    head,*parts=data.split(marker)
    blocks=[head]
    for body in parts:
        # Some very large lifted functions have over ten thousand cases.
        # Avoid the expensive Clang control flow passes just for those bodies.
        if body.count(b"case ")>7000:
            blocks.append(b"#ifdef __clang__\n__attribute__((optnone))\n#endif\n")
        blocks.extend((marker,body))
    return b"".join(blocks)
