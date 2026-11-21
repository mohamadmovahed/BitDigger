# Example Python tools for BitDigger. Every *.py file in this folder is loaded at startup;
# Tools > Python > Reload Python Tools picks up changes without restarting.
#
# A tool is a function decorated with @bd.tool. It receives:
#   bits    NumPy uint8 array of 0/1 values (the whole data or the selection)
#   params  dict of the settings declared in params=[...]
#   ctx     ctx.start, ctx.end (input range in bits), ctx.frame_bits, ctx.shift, ctx.fields,
#           ctx.progress(fraction), ctx.cancelled()
# and returns a 0/1 array (opened as a new document), a string (shown as a report),
# a tuple (bits, report), or None.

import numpy as np

import bitdigger as bd


@bd.tool("py.invert", "Invert Bits", "Python examples", "Outputs every input bit inverted.")
def invert(bits, params, ctx):
    return 1 - bits


@bd.tool("py.column_stats", "Frame Column Statistics", "Python examples",
         "For every bit position in the frame, the share of ones across all frames. Columns that are always 0 "
         "or always 1 are fixed fields such as sync words.",
         params=[bd.Int("min_frames", "Minimum frames", 2, 1, 1_000_000)])
def column_stats(bits, params, ctx):
    width = ctx.frame_bits
    # Align the input to frame boundaries.
    skip = (-(ctx.start - ctx.shift)) % width
    frames = (len(bits) - skip) // width
    if frames < params["min_frames"]:
        return f"Only {frames} complete frames in the input."
    columns = bits[skip:skip + frames * width].reshape(frames, width).mean(axis=0)
    fixed = [i for i, share in enumerate(columns) if share in (0.0, 1.0)]
    lines = [f"{frames} frames of {width} bits.",
             f"{len(fixed)} columns never change: {_ranges(fixed)}",
             "",
             "Share of ones per column (first 64 columns):"]
    for i, share in enumerate(columns[:64]):
        lines.append(f"  bit {i:4d}: {share:6.1%} {'#' * int(share * 20)}")
    return "\n".join(lines)


@bd.tool("py.parity", "Append Even Parity", "Python examples",
         "Splits the bits into words and appends an even-parity bit to each word.",
         params=[bd.Int("word", "Word size (bits)", 7, 1, 64)])
def append_parity(bits, params, ctx):
    n = params["word"]
    words = len(bits) // n
    data = bits[:words * n].reshape(words, n)
    parity = data.sum(axis=1, dtype=np.uint32) % 2
    # A 2-D array opens with one row per word (word + parity bit); dict(bits=..., frame_bits=...) also works.
    return np.hstack([data, parity[:, None].astype(np.uint8)])


def _ranges(indices):
    """[0,1,2,5,6] -> '0-2, 5-6'"""
    if not indices:
        return "none"
    out, start, prev = [], indices[0], indices[0]
    for i in indices[1:] + [None]:
        if i != prev + 1 if i is not None else True:
            out.append(f"{start}-{prev}" if start != prev else f"{start}")
            if i is not None:
                start = i
        if i is not None:
            prev = i
    return ", ".join(out)
