"""Minimal classic Mac resource fork parser."""
import struct


class Resource:
    __slots__ = ("attrs", "data", "id", "name", "type")

    def __init__(self, rtype, rid, name, attrs, data):
        self.type, self.id, self.name, self.attrs, self.data = rtype, rid, name, attrs, data


def parse(fork: bytes):
    data_off, map_off, data_len, map_len = struct.unpack(">IIII", fork[:16])
    m = fork[map_off:map_off + map_len]
    type_list_off, name_list_off = struct.unpack(">HH", m[24:28])
    ntypes = struct.unpack(">h", m[type_list_off:type_list_off + 2])[0] + 1
    out = []
    for i in range(ntypes):
        p = type_list_off + 2 + i * 8
        rtype = m[p:p + 4]
        count, ref_off = struct.unpack(">hH", m[p + 4:p + 8])
        for j in range(count + 1):
            q = type_list_off + ref_off + j * 12
            rid, name_off = struct.unpack(">hh", m[q:q + 4])
            attrs = m[q + 4]
            doff = struct.unpack(">I", b"\0" + m[q + 5:q + 8])[0]
            name = None
            if name_off != -1:
                n = name_list_off + name_off
                name = m[n + 1:n + 1 + m[n]]
            dlen = struct.unpack(">I", fork[data_off + doff:data_off + doff + 4])[0]
            body = fork[data_off + doff + 4:data_off + doff + 4 + dlen]
            out.append(Resource(rtype, rid, name, attrs, body))
    return out


def by_type(resources, rtype: bytes):
    return {r.id: r for r in resources if r.type == rtype}
