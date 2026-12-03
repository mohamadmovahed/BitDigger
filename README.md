# BitDigger

Bit-level analyzer for large binary files, for Linux and Windows.

BitDigger memory-maps files of any size (tested with 100 GB) and shows them as a black-and-white image
(one pixel per bit, or grayscale with N bits per pixel) or as binary, hex, octal or ASCII text, with a row width
of any number of bits — useful for finding frame structure in captured bit streams.
Search, sort, BCD, descramblers, Viterbi decoding and a plugin system are planned; see [docs/PLAN.md](docs/PLAN.md).

![BitDigger, dark theme](docs/images/bitdigger-dark.png)

## Download

**Windows:** `BitDigger-<version>-win64.exe` is an installer (Start-menu and desktop shortcuts, uninstaller).
`BitDigger-<version>-win64.zip` is the portable version: unzip it and run `bin\BitDigger.exe`. Both include
the Qt and Microsoft C++ runtimes. They are attached to each
[GitHub Release](https://github.com/mohamadmovahed/BitDigger/releases), and every CI run also builds them
(Actions → CI → artifact *BitDigger-windows*). Python scripting needs Python 3.12 (64-bit) with NumPy
(`py -m pip install numpy`) installed and on the `PATH`; everything else works without it.

**Linux:** build from source (below); a `.tar.gz` package is produced by CI.

## Current features (milestones 0–6)

- Opens files of any size instantly (read-only memory mapping, 64-bit offsets throughout).
- Modern light and dark themes (View → Theme; follows the system by default), icon toolbar.
- One display format at a time: **Image, Binary, Hex, Octal, ASCII, BCD** (`Ctrl+1` … `Ctrl+6`).
- **Image** format (empty space is gray, so it never looks like 0 or 1 bits): each pixel is N bits (1–16). With 1 bit, 0/1 are black/white; with N bits the gray level is
  proportional to the N-bit value (0 = black, all ones = white). "1 = white" swaps the polarity.
  Pixel size 1–64 px (`Ctrl`+wheel, `Ctrl+=` / `Ctrl+-`). At the correct frame width, fixed fields show as
  vertical stripes; at a wrong width they slant.
- Row (frame) width in bits, any value (`Ctrl+[` / `Ctrl+]` to adjust by 1, with `Shift` by 8), shared by all formats so fields and sorting stay aligned.
- **BCD** format with every variant selectable: digit code 8421 / Excess-3 / 2421 (Aiken) / 5421 / custom
  16-character table, **TBCD** (low nibble first), F as filler, C/D as sign. Invalid nibbles are shown in red.
- **LSB first** (bit order within each byte) and **Invert** (`Ctrl+Shift+L`, `Ctrl+Shift+I`) apply to all formats
  without copying data.
- **Inspector** panel (`Ctrl+I`): the selection as unsigned/signed (BE and LE), hex, binary, float32/64, ASCII,
  BCD and TBCD; with no selection, the common 8/16/32/64-bit values at the cursor.
- **Bookmarks** (`Ctrl+B` adds the selection, `F2` / `Shift+F2` next/previous) with editable names and colors,
  marked in the view. Saved with the view settings to `<file>.bitdigger` next to the data file (or in the
  application data folder when that folder is read-only). Nothing is written until you add a bookmark.
- **Find Strings** (`Ctrl+Shift+F`): lists every run of readable ASCII (8-bit or UTF-16 LE/BE, MSB or LSB
  first) and/or valid BCD / TBCD digits, with a minimum length, starting at byte, nibble or any bit position.
- **Find Pattern** (`Ctrl+F`): hex with `?` wildcards, binary with `x` don't-care bits, text (optionally
  case-insensitive) or BCD digits; any bit alignment, allowed bit errors, inverted matches.
- Searches run in the background on all cores with progress and cancel. Results appear in the **Results** panel
  (`Ctrl+R`): one tab per search, millions of rows (kept on disk), filter by text, sort, export to CSV,
  highlighted in the view; `F3` / `Shift+F3` jump to the next / previous result.
- **Extract rows** from search results into a new document (Results → *Extract Rows…*, or the checkbox in the
  search dialogs): either every row (frame) that contains a result, or one row starting at each result, which
  lines scattered frames up on their sync word.
- **Fields** (the **Fields** menu holds everything about fields): select bits (e.g. whole columns by dragging
  across the ruler) and choose **Add Field from Selection** (right-click or `Ctrl+D`) to define a named bit range
  in every frame — one field per selection. Fields show as colored columns and ruler bands; drag a band's edge
  to resize, click it to select its columns. The Fields menu also has Extract Field, Sort Frames by Fields,
  CRC Check / Finder, Column Statistics and Structure Template.
- **Counting from 1**: rows, bits, columns and field offsets are numbered from 1 (View → Offsets → Count from 1
  switches to 0). Hex byte addresses are file offsets and start at 0x0.
  The **Fields** panel edits name, offset, length and type (unsigned/signed BE/LE, hex, binary, ASCII, BCD, TBCD)
  and shows each field's value in the frame under the cursor. Fields are saved in the `.bitdigger` file.
- **Sort frames** (`Ctrl+Shift+S`) by up to three fields, ascending or descending, optionally one row per distinct
  key. The data is not changed: rows are shown in sorted order (`Ctrl+Shift+U` returns to file order). Large
  sorts run in the background and spill to temporary files (external merge sort): ~54 million frames sort in
  under a minute on 4 cores; temporary disk use is about 48 bytes per frame.
- Right-click menu: copy, add bookmark, add field, sort, inspect.
- **Tools** menu: tools run in the background on the whole data or the selection; their output opens as a new
  **document tab** you can view, search, sort and run more tools on (File → Save Data As writes it to a file).
  Built in: Differential / NRZ-I (decode and encode), Manchester (IEEE 802.3, G.E. Thomas, differential),
  Extract Field from Frames, Keep Every N-th Unit, Block Interleave / Deinterleave, Reverse Bit Order in
  Groups, XOR with Pattern, **Flip Every N-th Bit** (invert bit k of every group of N, optionally several bits;
  counting over the whole data or restarting at every row — which differs when the row width is not a multiple
  of N).
- **Python scripting** (optional at build time): a **Python console** (`Ctrl+Shift+P`) with the current data as
  NumPy arrays (`bd.data().bits()`), the selection, fields and frame width, and `bd.open_bits(...)` to open
  results as new documents. Python functions decorated with `@bd.tool` become tools in the Tools menu with
  generated settings dialogs; see [`scripts/examples.py`](scripts/examples.py) (Invert, Frame Column
  Statistics, Append Even Parity). Scripts load from `scripts` next to the executable, the user scripts folder
  (Tools → Python → Open Scripts Folder) and `BITDIGGER_SCRIPT_PATH`.
- **Channel coding** (Tools → Channel Coding, the `bitdigger_coding` plugin):
  - **Descrambler / Scrambler**: additive (synchronous) and self-synchronizing LFSR scramblers with presets
    (IEEE 802.11, DVB, CCSDS, SONET/SDH, PRBS7–31, V.34/V.32, 64b/66b) or any polynomial; optional restart
    at every row. Enter a polynomial as `x^15 + x^14 + 1` or just its tap exponents, `15 14 0`. Only additive
    scramblers take a seed; self-synchronizing ones fill their register from the data.
  - **Find Scrambler Polynomial**: Berlekamp–Massey on scrambled idle data or a PRBS gives the polynomial and the
    seed to descramble from the first bit.
  - **Convolutional Encode** and **Viterbi Decode**: rate 1/2–1/8 codes in octal notation, puncturing, inverted
    outputs, presets (NASA/CCSDS K=7, IEEE 802.11, DVB-S 2/3–7/8, GSM, 3GPP K=9, LTE); hard or 8-bit soft input;
    automatic alignment; the report estimates the channel error rate. About 7 Mbit/s for K=7 on one core.
  - **Convolutional Code Search**: finds how a code was sent when you only know the mother code (171, 133 by
    default). It tries both output orders (and optionally an inverted output), the puncturing pattern (none, the
    DVB-S rates, your own list, or every pattern up to a period, e.g. 4), every start within the puncturing
    period, and the demodulator's phase ambiguity: BPSK inversion, or QPSK's 4 rotations × I/Q swap with both
    bit-pair alignments. Each combination is Viterbi decoded on a short stretch and ranked by its re-encoding error
    rate against what random data gives for that code. Variants that decode equally well (for 171, 133 a 180°
    rotation gives the inverted data without errors) are told apart by a sync word in the decoded data, if you
    give one. Opens the best decode and says how to reproduce it by hand.
- **Rank Analysis (Gaussian Elimination)** (Tools → Analysis): every row is a row of a binary matrix over GF(2);
  columns never move. Two forms:
  - **Column elimination** (default): from left to right, each column has the earlier independent columns XORed
    into it, so a column that is a combination of earlier ones (a parity or copied bit, a constant) becomes **all
    zeros**. The pivot rows move to the top, so the k-th independent column has its 1 on row k with **only zeros
    above the diagonal**; the other rows follow (or are left out). The tab name gives the rank and the number
    of zero columns.
  - **Row elimination**: the upper triangular (row echelon) form with row operations; the rows that became zero
    follow.

  Works on whole rows or a selected column block.
- **IPv4 Packet Search** (Tools → Network): finds IPv4 packets whose header is valid (version 4, header length
  5–15 words, consistent total length, reserved flag 0, TTL > 0) and whose **header checksum is correct**, at byte
  boundaries or at any bit. The packets open in a new tab, one per row, zero-padded at the end to the length of the
  longest packet (the row width is set to match). The report lists lengths, protocols, offsets and addresses.
- **Write IPv4 Packets to PCAP** (Tools → Network): the same search, saved as a `.pcap` file (raw IPv4 link type)
  for Wireshark or tcpdump.

  ![IPv4 packets found in a bit stream that is 3 bits off byte alignment](docs/images/ipv4_packets.png)
- **Ethernet Frame Search** (Tools → Network): Ethernet frames found by their FCS (CRC-32), or without an FCS by
  a valid IPv4 / IPv6 / ARP header; VLAN tags, padding; one frame per row, optionally also saved as PCAP.
- **IPv6 Packet Search** (Tools → Network): IPv6 packets whose TCP / UDP / ICMPv6 checksum (with the IPv6
  pseudo-header) is correct, at byte boundaries or any bit; optionally saved as PCAP.
- **Packet panel** (View → Packet): decodes the packet at the start of the cursor's row (or at the cursor):
  Ethernet, VLAN, ARP, IPv4, IPv6, TCP, UDP, ICMP and ICMPv6, with every checksum checked (wrong ones in red).
  Click a field to select its bits.

  ![The packet panel decoding a packet found by IPv4 Packet Search](docs/images/packet_panel.png)
- **MPEG-TS Packet Search** (Tools → Protocols): 188, 192 (M2TS) and 204-byte transport stream packets, locked on
  repeating 0x47 sync bytes at byte or bit positions; PID list, continuity counter and transport errors.
- **CCSDS TM Transfer Frames** (Tools → Protocols): frames after the attached sync marker (with bit errors and
  inverted markers), CCSDS derandomization, frame length from the marker spacing; decodes spacecraft / virtual
  channel IDs and frame counter gaps.
- **CCSDS Space Packet Search** (Tools → Protocols): chains of space packets, APID filter, idle packets left out,
  sequence count gaps.
- **File Carver** (Tools → Protocols): PNG, JPEG, GIF, BMP, ZIP, PDF, ELF, Windows EXE / DLL, RIFF (WAV, AVI,
  WEBP), 7-Zip and SQLite files found by signature, with the size taken from each format's structure; can save
  them into a folder. The found files' bits open in a new tab, back to back (the report gives each file's
  offset) or one file per row. Works at byte or any bit position.
- **Entropy graph** (View → Entropy Graph, Ctrl+Shift+E): byte entropy along the whole data — constant areas,
  text, compressed / encrypted parts stand out; the visible part is marked and a click jumps there.

  ![Entropy graph of a file with zeros, text, compressed data, a repeating pattern and random data](docs/images/entropy.png)
- **Notes and reports**: bookmarks and fields have a **Note** column (saved in the project file). **File →
  Export Report…** writes the findings of the tab — the file, how a derived tab was made, bookmarks with their
  values and notes, fields with their values in the first rows and notes, search results and the selection —
  as a self-contained **HTML page** or a **CSV** table.
- **Compare with Tab** (Search → Compare with Tab, Ctrl+Shift+D): finds every run of differing bits against
  another open tab (optionally starting at a bit offset there); the differences are search results, so F3 /
  Shift+F3 step through them and both values are listed.
- **Autocorrelation** (Tools → Framing, `Ctrl+Alt+R`): correlates the selection (any kind; column blocks join the
  selected bits of each row) or the whole data with itself at every lag up to a chosen one. Bits are taken as
  −1 / +1 (r(k) = Σ x(i)·x(i+k) / (N − k)); *Remove the mean* also centres them, so data with more ones than zeros
  gets a baseline near 0 instead of the mean squared. Fast on all cores: small lags compare 64 bits at a
  time; from about 4,000 lags on it uses FFT block by block (overlap-save), with the same exact results. The window plots the
  result: **Zoom** tool (drag a range or a rectangle; wheel at the pointer; middle button pans; right-click or
  double-click shows all) and **Find Maximum** tool (drag over lags to mark the largest value and its lag; a click
  marks the nearest peak; lag 0 is ignored), a list of the strongest peaks, and **Use as Row Width** to set the
  columns of the view to the marked lag.
- **DVB-S2** (Tools → DVB-S2):
  - **BBFrame Analysis** (`Ctrl+Alt+B`): finds DVB-S2 / S2X baseband frames (10-byte BBHEADER with a correct CRC-8,
    normal or high efficiency mode, byte aligned or at any bit) and tries every IP encapsulation known from the
    [Don't Look Up](https://github.com/ucsdsysnet/dontlookup) study (MIT licence; the formats are implemented anew
    here): IP straight in the data field, byte-pair-swapped IP, MPEG-TS with the 0x47 sync byte, MPEG-TS whose sync
    byte carries the CRC-8 of the previous packet (aligned by SYNCD as in the standard and Newtec modems, or from
    the data field start), and GSE in four variants (standard length or "length − 2", 8-bit fragment ID or 6-bit ID
    + 2-bit counter) with fragment reassembly and CRC-32 check, ULE bridged frames and TS-Concat. Frames ending in a
    CRC-32 are detected. A window shows summary cards, a table of how much of the data each encapsulation explains
    (the best is starred), the stream settings (MATYPE: TS/GS, single / multiple streams and ISI, CCM / ACM,
    ISSYI, NPD, roll-off, UPL, DFL) and every frame (double-click to select it in the data). From there: IP packets
    or GSE PDUs to a new tab, **Save PCAP** for Wireshark, TS packets to a new tab or straight into the Transport
    Stream Analyzer, the data fields to a new tab, and TFTP-like UDP block transfers (`00 03` + block number +
    512 / 1024 bytes) saved as a file.
  - **Transport Stream Analyzer** (`Ctrl+Alt+T`, also in Tools → Protocols): for 188 / 192 / 204-byte packets.
    *Summary* cards (packets, bitrate from the PCRs, services, PIDs, TSID, network, continuity / transport /
    CRC errors, stream time) and the tables found; *Services* with their streams (codec, PID, language, CA system,
    now / next event); *PIDs* with what each carries, packet share bars, CC errors, scrambling, PCRs and PES stream
    IDs; *Tables* — PAT, CAT, PMT, NIT, SDT, EIT present / following, TDT / TOT — as a tree with decoded
    descriptors (service, network name, satellite / cable / terrestrial delivery, CA, language, teletext,
    subtitles, AC-3 …). Double-click a PID to select its first packet; save it all as HTML.
  - **BBFrame Extract** (tool, also for recipes and Python): finds the valid BBFrames and opens them **one per
    row** (BBHEADER + data field, or the data field only), padded with zeros to the longest, so the header fields
    line up in columns. It can also extract with one chosen (or the best) encapsulation: IP packets, TS packets,
    GSE PDUs or the data fields one after the other, optionally to PCAP. The BBFrame Analysis window has the same
    **Frames to New Tab**.
- **Voice** (Tools → Voice):
  - **Voice Player** (`Ctrl+Shift+A`, also View → Voice Player): plays the selection, the whole data or from the
    cursor as audio. Settings: encoding (signed / unsigned linear PCM, A-law or µ-law G.711), bits per sample
    (1–32), sample slot (e.g. 12-bit samples in 16-bit words), sample rate, interleaved channels, byte order and
    LSB-first sample bits. A column block selection plays those bits of every row one after the other — select
    timeslot 5 of every E1 frame and press Play. Play / pause / stop, loop, volume, a seek bar and a waveform
    (click to play from there); with *Follow in view* the bits being played are highlighted in green.
    **Save WAV…** writes the decoded audio as a 16-bit WAV file.
  - **G.711 Decode** and **G.711 Encode**: A-law / µ-law to 16-bit linear PCM in a new tab and back.
  - **Save Audio as WAV File**: the same decoding as the player, straight to a file.

  Playback uses Qt Multimedia; a build without it can still save WAV files.
- **Edit Bits** (Edit → Edit Bits, or right-click): invert the selected bits (`Ctrl+Alt+I`), set them to 0 / 1
  (`Ctrl+Alt+0` / `Ctrl+Alt+1`), write or insert bits typed in binary or hex (`Ctrl+Alt+W` / `Insert`: insert or
  overwrite at the selection start, fill the selection with a repeated pattern, or replace it), and delete the
  selected bits in place (`Delete`). Every kind of selection works, including several made with Ctrl. The file is
  never changed: the first edit opens an editable copy in a new tab ("… (edited)", in memory, up to 512 MiB),
  later edits change that copy, and `Ctrl+Z` / `Ctrl+Shift+Z` undo and redo them. Changed and inserted bits are
  underlined in orange; a • on the tab means edits not saved yet (File → Save Data As saves them, and closing
  asks first). With LSB first / Invert on, edits apply to the bits as shown.
- **Compare Side by Side** (Search → Compare Side by Side, Ctrl+Alt+D): shows another tab to the right of this
  one, optionally skipping bits at its start. The two views scroll, zoom and move the cursor together, display
  settings (format, columns, shift, bit order, inversion) apply to both, and the differing bits are highlighted
  in both. The bar above them counts the differing bits; F8 / Shift+F8 (or Next / Previous) select the next /
  previous run of differences. Close it with the ✕ in the bar.
- **Bit-Pattern Histogram** (Tools → Analysis): counts every n-bit value (1–16 bits, non-overlapping or sliding,
  optionally per row) and reports entropy, a chi-square test against uniform random data and a runs test.
- **Recipes** (Tools → Recipes): every tab made by a tool remembers the chain of tools and settings that made it.
  Save that chain as a named recipe and run it on other data in one step (e.g. descramble → sync align → RS
  decode → CRC check). Recipes are JSON files in the recipes folder.
- **Clock Recovery** (Tools → Line Codes): oversampled data (several samples per symbol) to symbols: estimates the
  samples per symbol, follows clock drift with a digital PLL locked to the edges, majority decision per symbol.
- **Resolve BPSK / QPSK Phase Ambiguity** (Tools → Line Codes): tries inversion (BPSK) or the 4 rotations × I/Q
  swap and both bit-pair alignments (QPSK) and keeps the variant where the sync word appears most.
- **Descrambler Search** (Tools → Channel Coding): tries every known scrambler self-synchronizing, additive from
  the start and additive restarted at every row (plus your own polynomials) and ranks them by sync word count
  or by structure (lowest entropy, also of the differentially decoded output); opens the best result, and says
  how to reproduce it with Descrambler / Scrambler.
  - *Seed / phase search*: an additive scrambler only descrambles from the right seed. Wherever the data before
    scrambling was constant (zeros, ones, 0101...), any L bits give the generator's phase, so the search runs the
    generator backwards from many such windows and keeps the seeds they agree on, for the start of the data or for
    every row restart. Short scramblers (degree 12 or less by default) are also tried with every seed.
  - *Unscrambled bits at the start of each row*: e.g. 32 when a sync marker is sent in the clear and the scrambler
    restarts after it (CCSDS).
  - *Search unknown polynomials*: every trinomial (or also pentanomial) up to a chosen degree. A self-synchronizing
    descrambler with the right polynomial cancels an additive scrambler at any phase, so each polynomial is tested
    without knowing the seed; the best ones then get the seed search.
  - *Differential decoding*: data that was differentially encoded before scrambling (or a repeated pattern with as
    many ones as zeros) shows its structure only after differential decoding; the better of the two counts, and the
    output is decoded too when that wins.
- **Interleaver Finder** (Tools → Channel Coding): tries block (rows × columns) and convolutional (Forney,
  branches × delay) interleavers on bits or bytes and ranks the deinterleaved data the same way.
- **Structure templates** (Frames → Structure Template, Ctrl+Shift+M): describe the frame layout in a small
  language and every row is decoded into a table; click a value to select its bits, **Add as Fields** turns the
  fixed-position fields into document fields. Examples for CCSDS TM frames, space packets, IPv4 and MPEG-TS are
  built in; templates are saved as `.bdt` files.

  ```
  u2      version == 0          # unsigned 2 bits; "== value" marks rows where it differs (red)
  u10     scid
  u3      vcid { 0: "real time", 7: idle }
  bool    ocf
  u8      mc_count
  hex(16) status
  if (ocf) { bytes(remaining / 8 - 4) data  hex(32) clcw } else { bytes(remaining / 8) data }
  ```

  Types: `uN` / `sN` (1–64 bits), `le16` / `le32` / `le64` (and `sle…`), `bool`, `bits(n)`, `hex(n)`,
  `bytes(n)`, `ascii(n)`, `bcd(n)`, `tbcd(n)`, `skip(n)`, `align(n)`; sizes are expressions over earlier
  fields, `remaining` and `pos`; blocks `if (…) {…} else {…}` and `repeat (n) {…}`.

  ![CCSDS TM frames decoded with a structure template](docs/images/template.png)
- **Find Floating-Point Numbers** (Search menu, Ctrl+Shift+G): runs of consecutive float (32-bit) and / or double
  (64-bit) numbers, big and / or little endian, whose values all lie in your valid range — e.g. at least 4
  numbers between -100 and 2000. Tiny values (as random bytes often give), zeros and overlapping "shadow" runs
  (the same bytes read with another size or byte order) are left out unless you allow them. Results go to the
  Results panel with the decoded values; F3 steps through them.

  ![Runs of float values found in telemetry rows](docs/images/floats.png)
- **Insert Tab** (Edit, Tools → Frames, `Ctrl+Alt+N`): inserts the data of another tab into this one, as a new
  tab: its **rows at one place** (cut to this tab's row width, before / after a row), its **columns at one place**
  (row by row, before / after a column: rows get wider), its **rows interleaved** with this tab's rows, or **one row
  every N rows**. The place comes from the selection (Row tool: a row, Column tool: a column) and can be edited.
  Each tab keeps its own row width; where one is shorter or narrower, zero bits fill in.
- **Bit grid** (View → Show Bit Grid When Zoomed In): in the Image view from 8-pixel zoom, thin lines between
  the bits and the rows; the byte boundary lines are drawn thicker.
- **Sort Rows** (toolbar, Tools → Frames, Ctrl+Alt+S): the selected column ranges (up to 3, in
  the order selected) are the sort keys, each with its most significant bit on the left or the right and
  ascending or descending; the rows show sorted in the tab or open sorted in a new tab.
- **Filter Rows** (toolbar, Tools → Frames, Ctrl+Shift+K): select some bits inside a row (or a Columns block),
  and the rows whose bits at that position equal — or differ from — the selected pattern open in a new tab. The
  pattern can be edited, with x / ? as don't-care bits, and **Allowed bit errors** lets rows match with up to that
  many differing bits.
- **Sync Word Search and Align** (Tools → Framing): finds a sync word (unique word) with optional bit errors and
  the inverted word (BPSK phase ambiguity: those frames are inverted back), then cuts the data into frames starting
  at each sync word, one per row. Select the sync word in the data before opening the tool and it becomes the
  pattern (or type it in binary / hex with don't-care bits). Frame length: the most common sync spacing, a fixed
  length, or up to the next sync word (zero-padded). The report shows the spacing histogram.
- **Frame Period Finder** (Tools → Framing): autocorrelation over a sample of the data finds the frame length
  from bits that repeat (sync words, headers, counters) and sets the row width to it.
- **HDLC / PPP Decode** (Tools → Framing): finds 0x7E flags and undoes the transparency — **bit stuffing**
  (synchronous HDLC: the zero after five ones is removed) or **byte stuffing** (asynchronous HDLC / PPP:
  0x7D escapes the next byte, which is XORed with 0x20) — handles aborts, checks the FCS and opens the frames one
  per row. FCS: CRC-16 X.25 / PPP, CRC-32, either, none, or **Custom**: any standard CRC preset or your own width,
  polynomial, initial value, final XOR and reflection, stored low or high byte first and / or bit-reversed.
- **Column Statistics** (Frames → Column Statistics, Ctrl+Shift+T): how often every bit position in the rows is 1
  and how often it changes between rows, as a colour strip under the ruler: constant bits (grey), counters
  (green), random / scrambled bits (red), other varying bits (amber). A table lists the detected fields
  (e.g. "Constant 0x1ACFFC1D", "Counter", "Random") and adds them as fields with one click.

  ![Frames aligned on the sync word, with column statistics and the detected fields](docs/images/column_stats.png)
- **CRC Check** (Tools → Error Control): checks the CRC of every row (data field and CRC field defined on the
  ruler) with 24 standard CRCs (CRC-8 … CRC-64, with their check values tested) or custom parameters, and how the
  CRC is stored (as is, little endian, bit reversed). Can output the rows with a correct or a wrong CRC.
- **CRC Finder** (Tools → Error Control): recovers an unknown CRC from rows: polynomial, reflection, initial
  value, final XOR and storage order. All polynomials are tried up to 16 bits; wider CRCs are tried with the
  polynomials of known standards.
- **Reed-Solomon Decode / Encode** (Tools → Error Control): GF(2^3) … GF(2^12), presets for CCSDS (255,223) and
  (255,239) in the dual basis, DVB/ATSC (204,188), (207,187) and more, or custom field polynomial, first root,
  root step, parity and shortened length; interleaving depth; codeblocks continuous or one per row. The report
  counts corrected symbols and uncorrectable codewords.
- **BCH / Hamming / Golay Decode / Encode** (Tools → Error Control): binary cyclic codes in systematic form —
  Hamming (7,4) … (63,57), BCH (15,7), (15,5), (31,21) (POCSAG), (31,16), (63,51), (63,45), (127,113),
  (255,239), Golay (23,12) and the extended (SECDED) versions, or any generator polynomial, length (shortened)
  and t.
- **Plugins**: more tools can be added as shared libraries in a `plugins` folder next to the executable (or in
  `BITDIGGER_PLUGIN_PATH`). Each tool declares its settings and BitDigger builds the dialog. See
  [Writing a plugin](#writing-a-plugin); `plugins/example` adds a Bit Statistics tool.
- Grouping (space every N bits) and bit shift (start rows at any bit) for frame alignment.
- Column ruler, offset gutter as hex byte offset, decimal bit offset or row number.
- **Four selection tools** (toolbar, Edit → Selection Mode, keys `1`–`4`): **Stream** (bits from a start to an
  end), **Row** (whole rows; also click the gutter), **Column** (the same bits in every row; also drag across the
  ruler, Shift+click extends) and **Box** (the same bits in a range of rows; also Alt+drag). The **Selection
  panel** shows the current tool's limits and keeps them in step with the mouse: Stream has start / end / length
  (bits or bytes), Row start / end / height, Column start / end / width, Box both. The three numbers of a range
  are linked: a new length or width moves the end, a new end changes the length, a new start moves the range and
  keeps its length. `Ctrl+L` jumps to the panel. The Inspector shows the selected range.
  **Multiple selections:** hold Ctrl while dragging (in the data, on the ruler or the gutter) to add a selection
  instead of replacing it; a plain click starts over. Copy, Copy to New Tab, Delete to New Tab, Add Field and
  Sort Rows use all of them. **Clear Selection** (toolbar, Edit menu, `Esc`) drops every selection and leaves
  only the cursor. Choosing a selection tool while the Hand or Zoom tool is active switches back to the Select
  pointer.
- **Copy to New Tab** (`Ctrl+Shift+N`, Tools → Bits, right-click): opens the selected bits as a new document; a
  column block keeps its shape (its width becomes the new row width). All copy formats follow the selection mode.
- **Delete Selection to New Tab** (`Ctrl+Shift+Del`, Tools → Bits, right-click): a new tab with the data without
  the selected bits, rows or columns (deleting whole columns makes the rows narrower). The file is not changed.
- Click the gutter to select a row; the status bar shows the selection size and value, and the row, column and
  bit under the mouse pointer as it moves over the data.
- **Columns** (toolbar): the number of bits in each row (the frame width); next to it, what that is in the
  current format and the total number of rows.
- **Decoders** (plugin `bitdigger_decoders`):
  - **Gray Code** (Line Codes): Gray ↔ binary for words of 1–64 bits.
  - **8b/10b** (Line Codes): decode aligned on the K28.5 comma, with control characters, invalid symbols and
    running-disparity errors in the report; or encode (Gigabit Ethernet, Fibre Channel, PCIe 1–2, SATA, USB 3.0).
  - **64b/66b** (Line Codes): block alignment from the sync headers, x^58 + x^39 + 1 descrambling, payloads one
    block per row, control block types in the report (10G+ Ethernet).
  - **CAN Frames** (Protocols): classic CAN 2.0A/B from bus bits — destuffing, identifier, DLC, data, CRC-15 — one
    frame per row.
  - **ASN.1 BER / DER** (Protocols): the tag / length / value tree with integers, strings, OIDs and times.
  - **AIS** (Protocols): NMEA `!AIVDM` sentences (multi-part joined, checksums checked) or message bits per row;
    position reports, base stations, static and voyage data.
  - **Mode S / ADS-B** (Protocols): DF17/18 squitters and DF11 replies found at any bit by their CRC-24; call sign,
    altitude, CPR position (even + odd frame) and velocity.
- **Position Reports** (Tools → Protocols): finds and decodes positions anywhere in the data —
  NMEA 0183 (GGA, RMC, GLL, GNS, checksums checked), APRS, **MGRS** and **UTM** grid references, Plus Codes,
  coordinates written as text (decimal degrees, degrees and decimal minutes, degrees-minutes-seconds), GPX, KML,
  Cursor on Target, SBS-1 (BaseStation), u-blox UBX NAV-PVT / NAV-POSLLH (Fletcher checksum) and RTCM 3 reference
  stations 1005 / 1006 (CRC-24Q, Earth-centred coordinates converted to latitude, longitude and height). Each
  position is also given as MGRS; altitudes say what they are measured from. Save them as GPX, KML or CSV.
  AIS and ADS-B have their own decoders (above).
- **Find Coordinates (Binary)** (Tools → Analysis): in records of an unknown binary format, one per row, the byte
  offsets of latitude / longitude pairs that are plausible and change smoothly — 32-bit integers in 1e-7 or 1e-6
  degrees, Garmin semicircles, float or double, either byte order. When the same bits fit several scales, the most
  common is shown first and the others are named.
- **Find Compressed Data** (Tools → Analysis): zlib, gzip and ZIP entries (deflate or stored) are decompressed by
  BitDigger's own decoder and their checksums checked, so every hit is real; xz, zstd, bzip2, LZ4 and 7z are
  recognised by their headers. Opens the decompressed streams one per row.
- **Find Timestamps** (Tools → Analysis): Unix seconds / milliseconds / microseconds, NTP, GPS and Windows
  FILETIME, big or little endian, in a year range — byte-aligned columns of the rows whose values are dates that
  rarely go back (with the typical step), or chains of increasing dates anywhere in the data. Readings one byte
  off and the same bits in another format are recognised and not listed twice.
- **Randomness Tests (NIST)** (Tools → Analysis): frequency, block frequency, runs, longest run, serial, approximate
  entropy, cumulative sums and linear complexity after NIST SP 800-22, with P-values and a verdict. Encrypted or
  well-compressed data passes; scrambled-but-structured data fails (an LFSR fails linear complexity).
- **Find Frame Structure** (Tools → Framing, `Ctrl+Alt+F`): the frame length (autocorrelation, checked at its
  multiples), where frames start and the sync word (bits constant in every frame), verified against the data with a
  confidence. **Apply** sets the columns and shift and adds a `sync` field.
- Go to offset (`Ctrl+G`): decimal, hex (`0x400`, `400h`) and byte.bit (`0x400.3`).
- **Arithmetic in number boxes**: the Columns box and every other number spin box, the selection panel,
  Select Range, Go to and the float-search limits take simple math such as `8*10`, `(8+10)*2`, `188*8 - 0x10`,
  `2^10` or `1 << 12`. Supported: `+ - * / %`, parentheses, `^` or `**` (power), `<< >>`, decimal, `0x` hex,
  `0b` binary and `h`-suffix hex. Press Enter (or leave the box) and the result replaces the expression and is used;
  division is whole-number (`7/2` = 3) except in real-number boxes. A result out of range is not applied.
- **Copy** (`Ctrl+C`, toolbar button with a dropdown, right-click menu): as shown, binary, hex bytes, C array,
  Base64, the cursor offset, or the view as an image.
- **Hand tool** (`H`, toolbar): drag to move the view like a map, with a short glide on release. `V` returns to
  the select tool; holding `Space` or dragging with the middle mouse button moves the view with any tool.
- The right-hand panels (Selection, Inspector, Fields, Bookmarks, Packet, AI Chat) are tabs of one full-height
  area by default; drag a tab out to place it elsewhere. Tool reports open in their own window that scrolls, with
  Copy and Save As, and can stay open while you work.
- Recent files, drag and drop. Right-click a tab to close it, the other tabs, the tabs to its right or left, or
  all tabs; middle-click closes a tab.
- **Zoom** toward the mouse: `Ctrl`+wheel and `Ctrl+=` / `Ctrl+-` keep the bits under the mouse pointer in place.
  The **Zoom tool** (toolbar magnifier, `Z`): drag a rectangle and that area fills the view; click to zoom in at
  a point, Alt+click or right-click to zoom out. In Image view, zoomed to 6 pixels per bit or more, lines mark
  where every byte of the file starts (View → Show Byte Boundaries When Zoomed In).

## Packet lengths

Tools that output packets of different lengths — IPv4 / IPv6 / Ethernet search, HDLC / PPP, BBFrame Extract and
BBFrame Analysis (frames, IP packets, GSE PDUs), CCSDS space packets, the file carver (one file per row) and Python
tools — open them one per row, padded with zeros to the longest, and give the tab the **length of each packet**.
The lengths are metadata, not bits of the data, and belong to the packet row width: at another width they are
hidden until you go back.

- **Length column** after the offsets (View → Show Packet Lengths; View → Packet Length Format: bytes in decimal,
  hex or binary, or bits), the **padding** after each packet shaded, and the cursor row's packet length in the
  status bar.
- **Sort Rows** and **Sort Frames by Fields** take the packet length as a key (Sort Rows can sort by length alone);
  **Filter Rows** has a length condition (=, ≠, <, ≤, >, ≥, between) alone or with a bit pattern.
- The lengths follow the rows: sort into a new tab, filter, copy rows or a column block, delete rows or whole
  columns, Insert Tab, CRC Check output, tool chains in recipes.
- **CRC Check** and **CRC Finder** can take the CRC as the last bits of each packet (Where the CRC is → the last
  bits of each packet); the finder searches the most common length and checks the result on all packets.
- The **packet panel** decodes only the packet, and **File → Save Packets As** writes them without the padding
  (one after the other) or as PCAP (raw IP or Ethernet).
- **Fields → Set Packet Lengths from Field**: any rows become packets with the length read from a field (value ×
  bytes / bits / 16- or 32-bit words, counted from the row start, the field start or the field end, plus a
  constant) — e.g. the IPv4 total length or a GSE length field. **Clear Packet Lengths** removes them.

## AI agents (MCP)

AI agents can analyse the data open in BitDigger: ask Claude Code, Codex, Gemini CLI, LM Studio or any other
[Model Context Protocol](https://modelcontextprotocol.io) client "what is in the current tab?" and it uses
BitDigger's own tools to find out — frame period, sync words, header fields, counters, scrambling — and quotes the
bit offsets so you can check them. Cloud and local models both work: the client chooses the model.

1. **View → AI Agents (MCP)** and tick **Allow AI agents to use BitDigger**. It is off until you switch it on.
2. Register the `bitdigger-mcp` program (installed next to BitDigger) once in your client. The panel shows the exact
   commands with the right path, e.g.

   ```
   claude mcp add bitdigger -- /path/to/bitdigger-mcp
   codex mcp add bitdigger -- /path/to/bitdigger-mcp
   gemini mcp add bitdigger /path/to/bitdigger-mcp
   ```

   or, in clients configured with JSON (Claude Desktop, Cursor, LM Studio, ...):
   `{"mcpServers": {"bitdigger": {"command": "/path/to/bitdigger-mcp"}}}`. Check your client's documentation
   for where that goes.
3. Ask the agent about your data. It works on the tabs you have open and sees your column width, fields, packet
   lengths and selection.

**What agents may see** is your choice, enforced by BitDigger whatever the client or model does:

- *Statistics only*: sizes, statistics, search positions and tool reports, never the bits themselves (and no values
  of constant columns);
- *Limited raw bits* (default): raw bits too, up to a number of bits per call, optionally only from inside your
  selection;
- *Full access*.

Tool reports can quote decoded content (strings, packet contents): untick *Allow analysis tool reports* to hide them.
Every call agents make is listed in the panel's activity log, with its arguments and result; **Cancel Running
Calls** stops them, and editing the data waits until running calls finish.

Tools to look at the data (they change nothing):

| Tool | What it does |
|---|---|
| `list_tabs`, `tab_summary` | open tabs; size, rows, fields, packet lengths, selection, entropy profile |
| `read_bits`, `read_rows` | raw bits as hex or binary, linear or laid out as frames (within the data policy) |
| `bit_statistics` | share of ones, transitions, longest runs, byte entropy, common byte values |
| `column_statistics` | each bit column of the rows: constant (with its value), counter, random or varying |
| `autocorrelation` | peaks of the ±1 autocorrelation (FFT): the frame period |
| `search_pattern` | hits of a sync word, the most common distances between them, where they fall in the rows |
| `find_frame_structure` | frame length, frame start and sync word in one call, with a confidence |
| `field_statistics` | a field's values over the rows: range, common values, counters, timestamps, length fields |
| `scan_transforms` | tries inversion, bit order, NRZ-I, Manchester and every known descrambler, ranked by structure |
| `render_view` | a picture of the rows (one pixel per bit, fields as coloured bars, packet padding in blue) for models that read images; counts as raw data, and *Allow pictures* switches it off |
| `match_signatures`, `list_signatures` | compares the data with the format signatures (built-in and yours) and ranks the matches, with evidence |
| `get_notes` | your notes on this file and the lessons kept across files: what earlier sessions found |
| `list_analysis_tools`, `run_analysis_tool` | BitDigger's tools (CRC finder, descrambler search, HDLC, line codes, DVB, ...) with their reports and statistics of their output |

Actions, so the agent can show you what it found — each needs your permission, set per kind in the panel:

| Kind (default) | Actions |
|---|---|
| Change the view (*Allow*) | `switch_tab`; `set_view` (columns, shift, format); `select` (bits, rows or a column block); `go_to`; `set_fields` (named fields with type and note); `add_bookmark` |
| Open tabs, set lengths, save signatures (*Ask me*) | `open_tool_output` (run a tool and open its output as a new tab, with the recipe step recorded); `set_packet_lengths` (from a length field, or clear); `save_signature` (the tab's layout as a format signature) |
| Write notes and lessons (*Allow*) | `add_note`: a note on this file (saved in its project) or a lesson for all files, signed by the agent |
| Add Python tools (*Ask me*, always) | `add_python_tool`: saves `agent_<name>.py` in your scripts folder and loads it into the Tools menu; you see the code before it is saved |

With *Ask me*, the request appears at the top of the AI Agents panel (the panel opens and the window flashes):
**Allow**, **Deny**, or **Always Allow** for that kind. *Never* refuses without asking. A request the agent
cancels disappears. Tabs an agent opens say so in their origin, and their recipe replays the steps without an AI.

`bitdigger-mcp` talks MCP over stdin/stdout and forwards tool calls to the running BitDigger over a local socket
that only your user account can open. Only one BitDigger window serves agents at a time.

**Over HTTP.** For clients that connect by URL, tick *Also serve MCP over HTTP* in the panel (port 8765 by
default). It listens on this computer only unless you tick *Allow other computers*, and every request needs the
access token shown there (*New Token* replaces it), e.g.
`claude mcp add --transport http bitdigger http://127.0.0.1:8765/mcp --header "Authorization: Bearer <token>"`.
Requests from web pages of other sites are refused. Clients that only connect to public HTTPS servers (such as
ChatGPT) need the endpoint published through a tunnel or reverse proxy you trust.

**Without the window (headless).** `bitdigger-mcp --headless` serves the same tools on its own, for scripts, servers
and batch work: the agent opens files with `open_file` (only inside `--root`, the current folder by default) or you
name them on the command line, and tabs live in memory. Nobody is there to ask, so the command line decides:
`--policy stats|limited[:BITS]|full`, `--no-reports`, `--allow none|view|memory|create` (comma separated, `view,memory` by default; Python tools need the window),
`--plugins DIR`. With `--http PORT` it serves HTTP on 127.0.0.1 instead of stdio (token from `BITDIGGER_MCP_TOKEN`,
or printed at start). `bitdigger-mcp --help` lists everything.

### Knowledge that grows as you work

BitDigger keeps what you and your agents learn, so the next session starts further along. Everything is plain
JSON in BitDigger's data folder (e.g. `~/.local/share/BitDigger` on Linux, `%APPDATA%\BitDigger` on Windows), which
you can read, edit, back up or share; `BITDIGGER_DATA_DIR` points it elsewhere.

- **Format signatures.** **Fields → Recognise Format...** (Ctrl+Alt+K) compares the tab with every known format —
  by sync word, frame length, bit column classes and entropy — and lists the matches with their evidence; **Apply**
  sets the columns, shift and fields. Built in: MPEG transport stream, CCSDS ASM, HDLC/PPP flags, 8b/10b comma,
  Ethernet preamble, DVB-S2 start of frame and GPS L1 C/A navigation. Once you have worked a format out,
  **Fields → Save Layout as Format Signature...** stores its frame length, sync word, column classes, fields and
  recipe, and the next capture of that format is recognised in one step. **Manage Format Signatures...** deletes,
  imports and exports them (`signatures.json`), so a team can share a library.
- **Notes and lessons.** The **Notes** tab in the right sidebar holds notes on the current file (saved in its
  project file) and *lessons* that apply to every file ("this customer's captures are LSB first", "0x55AA in column
  0 means test frames"). Agents read them with `get_notes` before they start and add to them with `add_note`, so
  each session builds on the ones before.
- **Tools that prove useful become permanent.** BitDigger counts how often each tool runs, by you and by agents,
  and on which files (`tool_usage.json`). Agents see the Python tools earlier sessions wrote, marked *written by an
  AI agent* with how much they have been used, in `list_analysis_tools`, so they reuse them instead of writing new
  ones. Once an agent-written tool has worked 3 times on 2 different files, BitDigger asks whether to keep it.
  **Make Permanent** lets you choose its name, menu and description. Its id stays, so recipes that use it keep
  working, and its script loses the `agent_` prefix, so agents can no longer replace it. **Tools → Python →
  Agent-Written Tools...** lists them all with their code and use, to make permanent or delete.
- **Benchmark.** `bitdigger-mcp --benchmark` runs BitDigger's own analysis on generated captures with known answers
  (MPEG-TS plain, LSB first and NRZ-I coded, scrambled CCSDS frames, a custom telemetry format, GPS subframes,
  HDLC, NMEA, random data) and prints a score; it is part of the tests, so a change that makes analysis worse is
  caught. `bitdigger-mcp --write-benchmark DIR` writes the captures with `answers.json`, to measure how well an AI
  agent (or a person) does with BitDigger's help.

### AI Chat

**View → AI Chat** talks with a model inside BitDigger, using the same tools, data policy, permissions and
activity log as MCP clients — no other program needed.

- **Anthropic (Claude):** an API key (or `ANTHROPIC_API_KEY`); `claude-opus-5-5` by default, with an effort setting.
  Requests ask for an automatic fallback model when a safety classifier declines (`fallbacks: "default"`), and use
  prompt caching, since every turn resends the tools and the conversation.
- **OpenAI-compatible:** OpenAI, or a local server such as Ollama (`http://localhost:11434/v1`) or LM Studio
  (`http://localhost:1234/v1`), with the model name it serves. Agent quality depends on the model: small local
  models handle a few tool calls, larger ones longer investigations.

The panel says where your questions and tool results go. Each question may use up to *Tool calls per question*
tools (40 by default); then the assistant sums up and you can ask it to continue. **Stop** ends a request and its
tool calls; **New Chat** forgets the conversation. "bit N" and "bits A-B" in answers are links: click one to
select those bits. The API key is kept for the session unless you tick *Remember* (stored unencrypted in
BitDigger's settings).

## Building

Requirements: CMake 3.21+, Ninja, a C++20 compiler (GCC 13+, Clang 17+ or MSVC 2022) and Qt 6.4 or newer.
Catch2 v3 is used if installed, otherwise downloaded automatically.

### Linux (Ubuntu 24.04)

```sh
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-multimedia-dev libgl-dev catch2 python3-dev pybind11-dev python3-numpy
cmake --preset release
cmake --build --preset release
ctest --preset release
./build/release/src/app/BitDigger [file]
```

### Windows

Install Visual Studio 2022 (C++ workload) and Qt 6.8 for MSVC 2022 64-bit, then from a
*x64 Native Tools Command Prompt*:

```bat
set CMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
rem optional, for Python scripting (Python 3.12 64-bit from python.org):
python -m pip install pybind11 numpy
for /f %i in ('python -m pybind11 --cmakedir') do set pybind11_DIR=%i
cmake --preset release
cmake --build --preset release
ctest --preset release
build\release\src\app\BitDigger.exe
```

`cpack --config build/release/CPackConfig.cmake` creates a ZIP with the Qt runtime included.

## Python scripting

```python
>>> d = bd.data(); d                       # current document
<bitdigger.Data 'capture.bin', 888000 bits>
>>> b = d.bits()                           # NumPy uint8 array of 0/1
>>> frames = b[: len(b) // 296 * 296].reshape(-1, 296)
>>> bd.open_bits(frames[:, 48:208].ravel(), 'payload only')   # new document tab
```

A tool script:

```python
import bitdigger as bd

@bd.tool("my.invert", "Invert Bits", "My Tools", "Outputs every bit inverted.",
         params=[bd.Int("skip", "Skip first bits", 0, 0, 1000)])
def invert(bits, params, ctx):
    return 1 - bits[params["skip"]:]   # array -> new document, str -> report
```

Setting the frame (row) width of the result:

```python
    return frames2d                                  # a 2-D array (frames x bits): one frame per row
    return dict(bits=out, frame_bits=96, report="12 frames", name="Decoded")   # every key optional
```

In the console: `bd.open_bits(bits, frame_bits=96)` (a 2-D array also sets it), and `bd.set_frame_bits(96,
shift=3)` changes the current tab's frame width and shift.

Packet lengths (rows that are packets padded to one width): a tool reads `ctx.packet_lengths` (bits of each
row, or `None`) and returns `dict(bits=rows, frame_bits=w, packet_lengths=[...])`; in the console
`bd.packet_lengths()` and `bd.open_bits(rows, frame_bits=w, packet_lengths=[...])`.

Settings: `bd.Int`, `bd.Bool`, `bd.Choice`, `bd.Text`, `bd.Field`, `bd.Pattern` (bit pattern, filled from the
selected bits; `bd.parse_pattern(text)` gives `(value, care)` lists) and `bd.SaveFile` (output path with a Browse
button).

Python tools receive at most 2^31 bits (one byte per bit in memory); use a selection for larger files.
Console commands run on the GUI thread, so a long computation blocks the window until it finishes.

Build requirements: Python 3.8+ development files and pybind11 (`apt install python3-dev pybind11-dev
python3-numpy`, or `pip install pybind11 numpy` on Windows). Without them BitDigger builds without scripting
(or pass `-DBITDIGGER_WITH_PYTHON=OFF`). The interpreter is in a separate module (`bitdigger_python.dll` /
`.so` next to the executable) that is loaded at startup only if Python is installed, so BitDigger also runs on
machines without Python; scripting then shows as not available. The Windows installer and ZIP include their
own private Python with NumPy (the official embeddable distribution, isolated from any other Python on the
machine), so scripting works out of the box. A self-built Windows binary needs the matching Python (e.g. 3.12
64-bit) on the `PATH`, or `-DBITDIGGER_BUNDLE_PYTHON_DIR=<embeddable Python folder>` when packaging.
`BitDigger --python-self-test` checks that scripting and NumPy work.

## Writing a plugin

A plugin is a shared library with two exported functions (see `src/plugin_api/BitDiggerPlugin.h`):

```cpp
#include "plugin_api/BitDiggerPlugin.h"

class InvertTool : public bd::ITool {
public:
    bd::ToolInfo info() const override {
        return {"my.invert", "Invert Every Bit", "My Tools", "Outputs the inverse of each input bit."};
    }
    std::vector<bd::ParamDef> params() const override { return {}; } // settings shown in the dialog
    void run(const bd::ToolInput& in, const bd::ParamValues&, bd::ToolOutput& out,
             bd::JobControl& control) const override {
        bd::BitReader r(in.source, in.begin, in.end);
        while (!r.atEnd() && !control.cancelled()) {
            out.bits.writeBit(!r.readBit());
        }
    }
};

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() { return bd::kPluginApiVersion; }
BD_PLUGIN_EXPORT void bitdigger_register_tools(bd::ToolSink& sink) { sink.add(std::make_unique<InvertTool>()); }
```

Build it like `plugins/example` (a CMake `MODULE` library linked to `bitdigger_plugin_api`) with the same
compiler as BitDigger, and copy it into the `plugins` folder. Packets: `in.rowLength(row)` gives each input row's
packet length (the whole row when unknown), and a tool that outputs packets padded to `out.rowBits` fills
`out.rowLengths`. Plugin API version 2 (BitDigger 0.4) added the lengths: rebuild older plugins. **Tools → Plugins** lists what was loaded and why
a library was rejected.

## Layout

```
src/core        Pure C++ core (no Qt): bit sources, memory mapping, formats, search, sort, jobs
src/plugin_api  Tool / plugin interface (header)
src/python      Embedded Python (pybind11) module and its runtime loader: console and Python tools
scripts         Python tool scripts (examples)
src/tools       Built-in tools
src/gui         Qt Widgets UI: BitView (virtualized view), main window, panels, dialogs
src/agent       AI agent tools, MCP over local socket and HTTP, the chat agent (Qt Core / Network)
src/mcp_bridge  bitdigger-mcp: the stdio MCP server AI clients start, and headless mode
plugins/example Example external plugin (Bit Statistics)
src/app    Executable entry point
tests      Catch2 unit tests and offscreen GUI tests
docs       Project plan
```

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
