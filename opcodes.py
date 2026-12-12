"""Encode the opcode, prefix and ModRM bytes of common instruction forms."""
from collections import Counter
import struct


def combine(tokens, counts):
    """Use one tag for forms that nearly always occur together. Test
    just the predecessor at first sight, so we count one pair per form."""
    before = {}
    matches = Counter()
    prev = None
    for t in tokens:
        if counts[t] >= 16 and before.setdefault(t, prev) == prev and prev is not None:
            matches[t] += 1
        prev = t
    pairs = {t: before[t] for t, n in matches.items() if n >= 16 and 4 * n >= 3 * counts[t]}
    if not pairs:
        return tokens
    out = []
    prev = None
    for t in tokens:
        if prev is not None and pairs.get(t) == prev and len(out[-1]) + len(t) <= 7:
            out[-1] += t
        else:
            out.append(t)
        prev = t
    return out


def cluster(forms, tokens, short):
    """Put short tags followed by similar bytes in the same lc=3 model.
    A long tag's second byte also selects a model, but stays fixed."""
    index = {t: i for i, t in enumerate(forms)}
    follows = [Counter() for _ in range(256 + 8)]
    prev = None
    for t in tokens:
        i = index.get(t)
        if i is None:
            prev = None
            continue
        if i < short:
            first = last = i + 1
        else:
            offset, page = divmod(i - short, 255 - short)
            first, last = short + 1 + page, 256 + (offset >> 5)
        if prev is not None:
            follows[prev][first] += 1
        prev = last

    order = list(range(1, short + 1))
    for _ in range(12):
        # Estimate the bit cost of each tag's followers in each model.
        cost = []
        for group in range((short >> 5) + 1):
            hist = follows[256 + group].copy()
            for i, tag in enumerate(order, 1):
                if i >> 5 == group:
                    hist.update(follows[tag])
            bits = (sum(hist.values()) + 256).bit_length()
            price = [bits - (hist[b] + 1).bit_length() for b in range(256)]
            cost.append([sum(n * price[b] for b, n in row.items()) for row in follows[:short + 1]])
        changed = False
        for i, x in enumerate(order):
            a = (i + 1) >> 5
            best, gain = i, 0
            for j, y in enumerate(order):
                b = (j + 1) >> 5
                saved = cost[a][x] + cost[b][y] - cost[a][y] - cost[b][x]
                if saved > gain:
                    best, gain = j, saved
            if gain:
                order[i], order[best] = order[best], x
                changed = True
        if not changed:
            break
    # Keep the original length/byte order inside each model.
    for start in range(0, short + 1, 32):
        lo, hi = max(start - 1, 0), start + 31
        order[lo:hi] = sorted(order[lo:hi])
    forms[:short] = [forms[tag - 1] for tag in order]


def encode(tokens, cap=65025):
    counts = Counter(t for t in tokens if len(t) <= 7)
    # Pairing pays off in large dictionaries, where long tags occupy
    # at least one whole literal context (32 prefixes).
    if len(counts) > 32 * 255:
        tokens = combine(tokens, counts)
        counts = Counter(t for t in tokens if len(t) <= 7)
    # Once a table pays for itself, a long tag can be cheaper than
    # escaping even a single occurrence as a literal.
    if cap <= 0 or max(counts.values(), default=0) < 2:
        return b""
    cap = min(cap, 65025)
    forms = [t for t, _ in counts.most_common(cap)]
    count = len(forms)
    # With lc=3, the high three bits of the last byte select the next
    # literal model. Give long-tag prefixes whole models in large tables.
    pages = (count - 1) // 255
    aligned = ((pages + 31) // 32 * 32) * 255 + 1
    if pages > 32 and count < aligned <= cap:
        count = aligned
    short = 255 - (count - 1) // 255
    # Reserve the low second bytes of long tags for frequent forms.
    # Sort within each band to keep the column deltas small.
    frequent = max(short, sum(counts[t] >= 24 for t in forms))

    def by_length(form):
        return len(form), form

    forms = (sorted(forms[:short], key=by_length) + sorted(forms[short:frequent], key=by_length)
             + sorted(forms[frequent:], key=by_length))
    if short >= 32 and 255 - short >= 32:
        cluster(forms, tokens, short)
    tags = {}
    data = bytearray(struct.pack("<H", count))
    for i, form in enumerate(forms):
        data.extend(bytes([len(form)]) + form.ljust(7, b"\0"))
        if i < short:
            tags[form] = bytes([i + 1])
        else:
            offset, page = divmod(i - short, 255 - short)
            tags[form] = bytes([short + 1 + page, offset])
    # Each dictionary column repeats across adjacent, sorted forms.
    table = data[2:]
    del data[2:]
    for lane in range(8):
        column = table[lane::8]
        data.append(column[0])
        data.extend((b-a) & 255 for a, b in zip(column, column[1:]))
        data.extend(bytes(count - len(forms)))   # unused rows repeat the last
    literals = bytearray()
    for t in tokens:
        tag = tags.get(t)
        if tag is None:
            literals.extend(t)
            continue
        emit_literals(data, literals)
        data.extend(tag)
    emit_literals(data, literals)
    return data


def emit_literals(data, literals):
    for i in range(0, len(literals), 255):
        chunk = literals[i:i+255]
        data.extend((0, len(chunk)))
        data.extend(chunk)
    literals.clear()


def decode(data, size):
    if len(data) < 2:
        raise ValueError("invalid opcode dictionary")
    count, = struct.unpack_from("<H", data)
    pos = 2 + 8 * count
    if not 0 < count <= 65025 or pos > len(data):
        raise ValueError("invalid opcode dictionary")
    short = 255 - (count - 1) // 255
    rows = bytearray(data)
    for lane in range(8):
        value = 0
        for i in range(count):
            value = (value + data[2 + lane * count + i]) & 255
            rows[2 + 8 * i + lane] = value
    data = rows
    result = bytearray()
    while pos < len(data):
        tag = data[pos]
        pos += 1
        if tag == 0 or tag > short:
            if pos == len(data):
                raise ValueError("truncated opcode tag")
            extra = data[pos]
            pos += 1
        if tag == 0:
            start, length = pos, extra
            pos += length
        else:
            index = tag - 1
            if tag > short:
                page = index - short
                index = short + extra * (255 - short) + page
            if index >= count:
                raise ValueError("invalid opcode index")
            start = 3 + 8 * index
            length = data[start-1]
            if length > 7:
                raise ValueError("invalid opcode length")
        if not length or start + length > len(data) or length > size - len(result):
            raise ValueError("invalid opcode span")
        result.extend(data[start:start+length])
    if len(result) != size:
        raise ValueError("incomplete opcode stream")
    return result
