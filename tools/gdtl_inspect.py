#!/usr/bin/env python3
"""Independent reader for Level Timelapse .gdtl recordings (see docs/gdtl-format.md).

Written separately from the C++ library on purpose: it parses the container, verifies every CRC,
decompresses every chunk and walks every event envelope using only the written specification, so a
disagreement between this tool and the mod means either the spec or the code is wrong.
It needs nothing but the Python standard library.

    python tools/gdtl_inspect.py recording.gdtl            human-readable summary
    python tools/gdtl_inspect.py recording.gdtl --json     machine-readable summary
    python tools/gdtl_inspect.py recording.gdtl --events 20  also list the first 20 events
    python tools/gdtl_inspect.py recording.gdtl --chunks     also list every chunk

Exit status: 0 = intact file (footer and every CRC valid), 2 = readable only after recovery
(missing/damaged footer or a torn tail), 1 = not a readable .gdtl file.
"""
import argparse
import json
import struct
import sys
import zlib

MAGIC = b"\x89GDTL\r\n\x1a"
CHUNK_HEADER_SIZE, FOOTER_SIZE = 64, 64
MAX_CHUNK_RAW = 32 << 20
CHUNK_NAMES = {1: "events", 2: "keyframe", 3: "index", 4: "meta"}
EVENT_NAMES = {1: "SessionStart", 2: "SessionEnd", 3: "RecordingPaused", 4: "RecordingResumed", 5: "Bookmark",
               16: "ObjectsCreated", 17: "ObjectsDeleted", 18: "ObjectsTransformed", 19: "ObjectsPropertyChanged",
               20: "LevelSettingsChanged", 21: "UndoApplied", 22: "RedoApplied", 64: "CameraMoved",
               65: "SelectionChanged", 66: "CursorMoved", 67: "MouseClick", 68: "LayerChanged"}


class FormatError(Exception):
    pass


def crc32(b):
    return zlib.crc32(b) & 0xFFFFFFFF


def read_varint(buf, pos):
    result = 0
    for i in range(10):
        if pos >= len(buf):
            raise FormatError("truncated varint")
        b = buf[pos]
        pos += 1
        if i == 9 and b > 1:
            raise FormatError("varint overflows 64 bits")
        result |= (b & 0x7F) << (7 * i)
        if not b & 0x80:
            return result, pos
    raise FormatError("varint longer than 10 bytes")


def zigzag_decode(v):
    return (v >> 1) ^ -(v & 1)


def lz4_block_decompress(src, raw_size):
    """LZ4 block format (no frame): token, literals, 2-byte offset, match; last sequence has literals only."""
    out = bytearray()
    ip, n = 0, len(src)
    while True:
        if ip >= n:
            raise FormatError("lz4: missing token")
        token = src[ip]
        ip += 1
        lit = token >> 4
        if lit == 15:
            while True:
                if ip >= n:
                    raise FormatError("lz4: truncated literal length")
                b = src[ip]
                ip += 1
                lit += b
                if b != 255:
                    break
        if ip + lit > n:
            raise FormatError("lz4: literals run past the input")
        out += src[ip:ip + lit]
        ip += lit
        if ip == n:
            break
        if ip + 2 > n:
            raise FormatError("lz4: truncated offset")
        offset = src[ip] | (src[ip + 1] << 8)
        ip += 2
        if offset == 0 or offset > len(out):
            raise FormatError("lz4: bad match offset")
        ml = token & 15
        if ml == 15:
            while True:
                if ip >= n:
                    raise FormatError("lz4: truncated match length")
                b = src[ip]
                ip += 1
                ml += b
                if b != 255:
                    break
        ml += 4
        for _ in range(ml):
            out.append(out[-offset])
        if len(out) > raw_size:
            raise FormatError("lz4: output exceeds the declared size")
    if len(out) != raw_size:
        raise FormatError("lz4: output size differs from the declared size")
    return bytes(out)


def parse_tags(buf):
    tags, pos = {}, 0
    while pos < len(buf):
        tag, pos = read_varint(buf, pos)
        ln, pos = read_varint(buf, pos)
        if pos + ln > len(buf):
            raise FormatError("truncated metadata tag")
        tags[tag] = buf[pos:pos + ln]
        pos += ln
    return tags


def describe_identity(header, tags):
    """What the recording says about the level it belongs to (Phase 3, docs/storage.md): the timelapse id, the parent it was
    copied from, and the effective tags (header tags overlaid with every Meta chunk)."""
    def text(tag):
        v = tags.get(tag)
        return None if v is None else v.decode("utf-8", "replace")
    sketch = tags.get(9)
    sketch_n = None
    if sketch:
        try:
            sketch_n, pos = read_varint(sketch, 0)
            if pos + 8 * sketch_n != len(sketch) or sketch_n > 64:
                sketch_n = None
        except FormatError:
            sketch_n = None
    fp = tags.get(7)
    nil = "0" * 32
    return {
        "id": header["id"],
        "parent": None if header["parent"] == nil else header["parent"],
        "level_name": text(1), "mod_version": text(2), "platform": text(3), "display_name": text(4),
        "level_created": text(5), "game_level_id": text(8),
        "sketch_hashes": sketch_n,
        "fingerprint": (fp.hex() if fp is not None and len(fp) == 32 else header["fingerprint"]),
    }


def parse_header(data):
    if len(data) < 16:
        raise FormatError("file shorter than a header")
    if data[:8] != MAGIC:
        raise FormatError("bad magic: not a .gdtl file")
    major, minor, hsize = struct.unpack_from("<HHI", data, 8)  # the first 16 bytes are always enough for these
    if major != 1:
        raise FormatError("unsupported major version %d" % major)
    if hsize < 100 or hsize > (1 << 20):
        raise FormatError("implausible header size %d" % hsize)
    if hsize > len(data):
        raise FormatError("file ends inside the header")
    if crc32(data[:hsize - 4]) != struct.unpack_from("<I", data, hsize - 4)[0]:
        raise FormatError("header CRC mismatch")
    flags, gd_version = struct.unpack_from("<II", data, 16)
    (created,) = struct.unpack_from("<Q", data, 24)
    return {"version": "%d.%d" % (major, minor), "header_size": hsize, "flags": flags, "gd_version": gd_version,
            "created_unix_ms": created, "id": data[32:48].hex(), "parent": data[48:64].hex(),
            "fingerprint": data[64:96].hex(), "tags": parse_tags(data[96:hsize - 4])}


def parse_chunk_header(b):
    if len(b) != CHUNK_HEADER_SIZE or b[:4] != b"GDCK":
        raise FormatError("bad chunk sync")
    (_, ctype, codec, flags, stored, raw, pcrc, count, session, _r0, t0, t1, seq, _r1, hcrc) = \
        struct.unpack("<4sBBHIIIIIIQQQII", b)
    if crc32(b[:60]) != hcrc:
        raise FormatError("chunk header CRC mismatch")
    return dict(type=ctype, codec=codec, flags=flags, stored=stored, raw=raw, payload_crc=pcrc, count=count,
                session=session, t_start=t0, t_end=t1, first_seq=seq)


def parse_footer(b):
    (index_offset, index_size, chunk_count, event_count, recorded_ms, keyframes, sessions, flags, index_crc,
     _res, fcrc, magic) = struct.unpack("<QIIQQIIIIQI4s", b)
    if magic != b"GDTE":
        raise FormatError("footer end marker missing")
    if crc32(b[:56]) != fcrc:
        raise FormatError("footer CRC mismatch")
    return dict(index_offset=index_offset, index_size=index_size, chunk_count=chunk_count, event_count=event_count,
                recorded_ms=recorded_ms, keyframe_count=keyframes, session_count=sessions, flags=flags,
                index_payload_crc=index_crc)


def decompress(codec, stored, raw_size):
    if raw_size > MAX_CHUNK_RAW:
        raise FormatError("chunk larger than the sanity limit")
    if codec == 0:
        if len(stored) != raw_size:
            raise FormatError("stored chunk size mismatch")
        return bytes(stored)
    if codec == 1:
        return lz4_block_decompress(stored, raw_size)
    raise FormatError("unsupported codec %d" % codec)


def walk_events(raw, count, t_start):
    pos, t, events = 0, t_start, []
    for _ in range(count):
        dt, pos = read_varint(raw, pos)
        tf, pos = read_varint(raw, pos)
        action = 0
        if tf & 1:
            action, pos = read_varint(raw, pos)
        ln, pos = read_varint(raw, pos)
        if pos + ln > len(raw):
            raise FormatError("event payload runs past the chunk")
        t += dt
        events.append((t, tf >> 1, action, raw[pos:pos + ln]))
        pos += ln
    if pos != len(raw):
        raise FormatError("bytes left over after the last event")
    return events


def describe_event(ev):
    t, typ, action, payload = ev
    extra = ""
    try:
        if typ == 5:
            n, p = read_varint(payload, 0)
            extra = " label=%r" % payload[p:p + n].decode("utf-8", "replace")
        elif typ in (1, 2, 3, 4):
            v, _ = read_varint(payload, 0)
            extra = " wall_ms=%d" % zigzag_decode(v)
        elif typ == 16:
            n, _ = read_varint(payload, 1)
            extra = " origin=%d objects=%d" % (payload[0], n)
        elif typ in (17, 65):
            n, _ = read_varint(payload, 0)
            extra = " ids=%d" % n
        elif typ in (18, 19):
            n, _ = read_varint(payload, 0)
            cols, _ = read_varint(payload, _)
            extra = " objects=%d" % n
    except (FormatError, IndexError):
        extra = " <payload not decoded>"
    return "t=%-9d %-24s action=%-3d len=%-5d%s" % (t, EVENT_NAMES.get(typ, "Unknown(%d)" % typ), action, len(payload), extra)


def read_string(buf, pos):
    n, pos = read_varint(buf, pos)
    if pos + n > len(buf):
        raise FormatError("string runs past the end of its data")
    return buf[pos:pos + n], pos + n


def parse_index(raw):
    """Index payload: sections (u8 id, varint length, bytes). 1 chunk table, 2 sessions, 3 bookmarks, 4 flags."""
    idx = {"chunks": None, "sessions": [], "bookmarks": [], "flags": 0}
    pos = 0
    while pos < len(raw):
        sec = raw[pos]
        pos += 1
        ln, pos = read_varint(raw, pos)
        if pos + ln > len(raw):
            raise FormatError("index section runs past the index")
        body = raw[pos:pos + ln]
        pos += ln
        if sec == 1:
            n, p = read_varint(body, 0)
            if n * (8 + CHUNK_HEADER_SIZE) > len(body) - p:
                raise FormatError("index chunk table is truncated")
            idx["chunks"] = []
            for _ in range(n):
                (off,) = struct.unpack_from("<Q", body, p)
                ch = parse_chunk_header(body[p + 8:p + 8 + CHUNK_HEADER_SIZE])
                ch["offset"] = off
                idx["chunks"].append(ch)
                p += 8 + CHUNK_HEADER_SIZE
        elif sec == 2:
            n, p = read_varint(body, 0)
            for _ in range(n):
                s_ = {}
                s_["ordinal"], p = read_varint(body, p)
                flags = body[p]
                p += 1
                s_["has_start"], s_["has_end"] = bool(flags & 1), bool(flags & 2)
                v, p = read_varint(body, p)
                s_["wall_start"] = zigzag_decode(v)
                v, p = read_varint(body, p)
                s_["utc_offset"] = zigzag_decode(v)
                s_["gd_version"], p = read_varint(body, p)
                s_["mod_version"], p = read_string(body, p)
                s_["recording_flags"], p = read_varint(body, p)
                s_["duration_ms"], p = read_varint(body, p)
                s_["event_count"], p = read_varint(body, p)
                s_["first_chunk"], p = read_varint(body, p)
                s_["chunk_count"], p = read_varint(body, p)
                s_["end_t"], p = read_varint(body, p)
                v, p = read_varint(body, p)
                s_["wall_end"] = zigzag_decode(v)
                s_["end_reason"], p = read_varint(body, p)
                idx["sessions"].append(s_)
        elif sec == 3:
            n, p = read_varint(body, 0)
            for _ in range(n):
                session, p = read_varint(body, p)
                t, p = read_varint(body, p)
                label, p = read_string(body, p)
                idx["bookmarks"].append((session, t, label))
        elif sec == 4:
            idx["flags"], _ = read_varint(body, 0)
        # unknown sections are skipped
    if idx["chunks"] is None:
        raise FormatError("index has no chunk table")
    return idx


def derive_sessions(chunks, events_by_chunk):
    """What the session and bookmark tables must contain, derived from the chunks alone."""
    sessions, bookmarks = {}, []
    for i, ch in enumerate(chunks):
        if ch["type"] not in (1, 2):
            continue
        st = sessions.setdefault(ch["session"], dict(ordinal=ch["session"], has_start=False, has_end=False, wall_start=0,
                                                     utc_offset=0, gd_version=0, mod_version=b"", recording_flags=0,
                                                     duration_ms=0, event_count=0, first_chunk=i, chunk_count=0,
                                                     end_t=0, wall_end=0, end_reason=0))
        st["chunk_count"] += 1
        st["duration_ms"] = max(st["duration_ms"], ch["t_end"])
        if ch["type"] != 1:
            continue
        st["event_count"] += ch["count"]
        for (t, typ, _action, payload) in events_by_chunk[i]:
            st["duration_ms"] = max(st["duration_ms"], t)
            if typ == 1:
                v, p = read_varint(payload, 0); st["wall_start"] = zigzag_decode(v)
                v, p = read_varint(payload, p); st["utc_offset"] = zigzag_decode(v)
                st["gd_version"], p = read_varint(payload, p)
                st["mod_version"], p = read_string(payload, p)
                st["recording_flags"], p = read_varint(payload, p)
                st["has_start"] = True
            elif typ == 2:
                v, p = read_varint(payload, 0); st["wall_end"] = zigzag_decode(v)
                st["end_reason"], p = read_varint(payload, p)
                st["has_end"], st["end_t"] = True, t
            elif typ == 5:
                label, _ = read_string(payload, 0)
                bookmarks.append((ch["session"], t, label))
    return [sessions[k] for k in sorted(sessions)], bookmarks


def check_footer_and_index(data, hsize, index_chunk):
    """Everything a fast-path reader checks: footer, index chunk, and that the index describes a contiguous
    chunk list ending at the index. Does NOT look at the data chunks' payloads. Returns (footer, index)."""
    size = len(data)
    if size < hsize + FOOTER_SIZE + CHUNK_HEADER_SIZE:
        raise FormatError("file too small for a footer")
    footer = parse_footer(data[size - FOOTER_SIZE:])
    if footer["index_offset"] < hsize or footer["index_offset"] + footer["index_size"] + FOOTER_SIZE != size:
        raise FormatError("footer does not point at a valid index position")
    ih = parse_chunk_header(data[footer["index_offset"]:footer["index_offset"] + CHUNK_HEADER_SIZE])
    if ih["type"] != 3 or ih["stored"] + CHUNK_HEADER_SIZE != footer["index_size"]:
        raise FormatError("index chunk header is inconsistent with the footer")
    stored = data[footer["index_offset"] + CHUNK_HEADER_SIZE:footer["index_offset"] + footer["index_size"]]
    if crc32(stored) != ih["payload_crc"] or crc32(stored) != footer["index_payload_crc"]:
        raise FormatError("index payload CRC mismatch")
    idx = parse_index(decompress(ih["codec"], stored, ih["raw"]))
    recorded = sum(s_["duration_ms"] for s_ in idx["sessions"])
    events = sum(c["count"] for c in idx["chunks"] if c["type"] == 1)
    keyframes = sum(1 for c in idx["chunks"] if c["type"] == 2)
    if (len(idx["chunks"]), events, keyframes, len(idx["sessions"]), recorded) != (
            footer["chunk_count"], footer["event_count"], footer["keyframe_count"], footer["session_count"], footer["recorded_ms"]):
        raise FormatError("index totals disagree with the footer")
    pos = hsize
    for c in idx["chunks"]:
        if c["offset"] != pos or c["raw"] > MAX_CHUNK_RAW:
            raise FormatError("index chunk table is not contiguous")
        pos = c["offset"] + CHUNK_HEADER_SIZE + c["stored"]
    if pos != footer["index_offset"]:
        raise FormatError("index chunk table does not end at the index")
    return footer, idx


def inspect(data):
    header = parse_header(data)
    hsize = header["header_size"]
    size = len(data)

    # ---- 1. scan the chunks: this is also how a damaged file is recovered
    chunks, pos, valid_end, notes = [], hsize, hsize, []
    index_chunk = None
    while size - pos >= CHUNK_HEADER_SIZE:
        try:
            ch = parse_chunk_header(data[pos:pos + CHUNK_HEADER_SIZE])
        except FormatError as e:
            notes.append("scan stopped at offset %d: %s" % (pos, e))
            break
        end = pos + CHUNK_HEADER_SIZE + ch["stored"]
        if end > size:
            notes.append("scan stopped at offset %d: chunk is cut off by the end of the file" % pos)
            break
        ch["offset"] = pos
        stored = data[pos + CHUNK_HEADER_SIZE:end]
        if ch["type"] == 3:  # index chunk: derived data, never part of the recording
            index_chunk = (ch, stored)
            pos = end
            continue
        if ch["raw"] > MAX_CHUNK_RAW:
            notes.append("scan stopped at offset %d: chunk larger than the sanity limit" % pos)
            break
        if crc32(stored) != ch["payload_crc"]:
            notes.append("scan stopped at offset %d: payload CRC mismatch" % pos)
            break
        ch["raw_bytes"] = decompress(ch["codec"], stored, ch["raw"]) if ch["type"] in (1, 4) else None
        chunks.append(ch)
        valid_end = end
        pos = end

    # ---- 2. every event envelope
    by_type, ev_list, events_by_chunk = {}, [], {}
    for i, ch in enumerate(chunks):
        if ch["type"] != 1:
            continue
        evs = walk_events(ch["raw_bytes"], ch["count"], ch["t_start"])
        if evs and evs[-1][0] != ch["t_end"]:
            raise FormatError("chunk end time does not match its events")
        events_by_chunk[i] = evs
        for ev in evs:
            by_type[ev[1]] = by_type.get(ev[1], 0) + 1
            ev_list.append(ev)
    sessions, bookmarks = derive_sessions(chunks, events_by_chunk)

    # ---- 3. footer + index (the fast path), then cross-check the index against the scan
    footer, index, footer_note, intact = None, None, None, False
    try:
        footer, index = check_footer_and_index(data, hsize, index_chunk)
    except FormatError as e:
        footer_note = str(e)
    if footer is not None:
        scan_table = [(c["offset"], {k: v for k, v in c.items() if k not in ("offset", "raw_bytes")}) for c in chunks]
        idx_table = [(c["offset"], {k: v for k, v in c.items() if k != "offset"}) for c in index["chunks"]]
        if scan_table == idx_table:
            intact = True
            if [{k: v for k, v in s_.items()} for s_ in sessions] != index["sessions"]:
                raise FormatError("session table in the index disagrees with the events")
            if bookmarks != index["bookmarks"]:
                raise FormatError("bookmark table in the index disagrees with the events")
            cosmetic = any(64 <= t <= 127 for t in by_type)
            if bool(index["flags"] & 1) != cosmetic or bool(footer["flags"] & 1) != cosmetic:
                raise FormatError("cosmetic-events flag disagrees with the events")
        else:
            footer_note = "the index lists chunks that differ from what the file actually contains (data damage)"

    effective_tags = dict(header["tags"])
    for ch in chunks:
        if ch["type"] == 4:
            try:
                effective_tags.update(parse_tags(ch["raw_bytes"]))
            except FormatError as e:
                notes.append("a Meta chunk at offset %d could not be read and was ignored: %s" % (ch["offset"], e))

    summary = {
        "footer_ok": footer is not None,           # what a fast-path reader accepts
        "intact": intact,                          # footer ok AND every chunk verified AND index == scan
        "trailing_bytes": size - valid_end,        # bytes after the last valid data chunk (index + footer when intact)
        "valid_end": valid_end, "file_size": size,
        "chunks": len(chunks), "event_chunks": sum(c["type"] == 1 for c in chunks),
        "keyframe_chunks": sum(c["type"] == 2 for c in chunks), "meta_chunks": sum(c["type"] == 4 for c in chunks),
        "events": sum(by_type.values()), "sessions": len(sessions), "recorded_ms": sum(s_["duration_ms"] for s_ in sessions),
        "events_by_type": {str(k): v for k, v in sorted(by_type.items())},
        "identity": describe_identity(header, effective_tags),
    }
    return header, summary, chunks, footer, footer_note, notes, ev_list


def main():
    ap = argparse.ArgumentParser(description="Inspect a Level Timelapse .gdtl recording")
    ap.add_argument("file")
    ap.add_argument("--json", action="store_true", help="print the summary as JSON")
    ap.add_argument("--events", type=int, default=0, metavar="N", help="also list the first N events")
    ap.add_argument("--chunks", action="store_true", help="also list every chunk")
    args = ap.parse_args()
    try:
        with open(args.file, "rb") as f:
            data = f.read()
        header, summary, chunks, footer, footer_note, notes, evs = inspect(data)
    except (FormatError, OSError) as e:
        print("not readable: %s" % e, file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps(summary, sort_keys=True))
    else:
        ident = summary["identity"]
        print("file        %s (%d bytes)" % (args.file, summary["file_size"]))
        print("format      v%s, GD %d, id %s" % (header["version"], header["gd_version"], header["id"]))
        print("level       %s%s" % (json.dumps(ident["level_name"]), "" if ident["display_name"] is None else "  (shown as %s)" % json.dumps(ident["display_name"])))
        print("copy of     %s" % (ident["parent"] or "-"))
        print("game id     %s    created stamp %s    sketch %s" % (
            json.dumps(ident["game_level_id"]) if ident["game_level_id"] is not None else "none",
            json.dumps(ident["level_created"]) if ident["level_created"] is not None else "none",
            "%d hashes" % ident["sketch_hashes"] if ident["sketch_hashes"] is not None else "none"))
        print("written by  mod %s on %s" % (ident["mod_version"] or "?", ident["platform"] or "?"))
        print("status      %s" % ("intact: footer, index, session/bookmark tables and every chunk CRC verified" if summary["intact"] else
                                  "RECOVERED: %s; %d byte(s) after the last valid chunk" % (footer_note or "chunk damage", summary["trailing_bytes"])))
        if not summary["intact"]:
            for n in notes:
                print("            note: " + n)
        print("chunks      %d (%d event, %d keyframe, %d meta)" % (summary["chunks"], summary["event_chunks"], summary["keyframe_chunks"], summary["meta_chunks"]))
        print("sessions    %d, recorded time %.1f s, events %d" % (summary["sessions"], summary["recorded_ms"] / 1000.0, summary["events"]))
        for t, n in summary["events_by_type"].items():
            print("            %-24s %d" % (EVENT_NAMES.get(int(t), "Unknown(%s)" % t), n))
    if args.chunks:
        for c in chunks:
            print("chunk @%-9d %-8s codec=%d stored=%-7d raw=%-7d count=%-6d session=%d t=%d..%d seq=%d" % (
                c["offset"], CHUNK_NAMES.get(c["type"], "type%d" % c["type"]), c["codec"], c["stored"], c["raw"],
                c["count"], c["session"], c["t_start"], c["t_end"], c["first_seq"]))
    for ev in evs[:args.events]:
        print(describe_event(ev))
    return 0 if summary["intact"] else 2


if __name__ == "__main__":
    sys.exit(main())
