"""Dump FBX unit-related fields (GlobalSettings / UnitScaleFactor) for diagnosis.

Binary FBX parser that walks the node tree and prints unit info + a couple of
vertex coordinate samples so we can compare 现网(cm) vs 我的(m) modeling scale.
"""
import struct
import sys


def parse_fbx(path):
    with open(path, 'rb') as f:
        data = f.read()
    magic = b'Kaydara FBX Binary  \x00'
    assert data[:len(magic)] == magic, data[:21]
    pos = len(magic)
    version = struct.unpack('<I', data[pos:pos + 4])[0]
    pos += 4

    collected = []  # (depth, name, props)

    def walk(p, depth):
        while p + 13 <= len(data):
            if data[p:p + 4] == b'\x00\x00\x00\x00':
                if data[p:p + 13] == b'\x00' * 13:
                    return p + 13
            end_offset, num_props, prop_list_len = struct.unpack('<III', data[p:p + 12])
            name_len = data[p + 12]
            name = data[p + 13:p + 13 + name_len].decode('utf-8', 'replace')
            p2 = p + 13 + name_len
            # FBX property type chars:
            #  Y=int16  C=bool(1B)  I=int32  F=float  D=double  L=int64
            #  S=string  R=raw  + arrays:  b(bool[]) f(float[]) d(double[]) l(int64[]) i(int32[])
            props = []
            for _ in range(num_props):
                t = data[p2]
                p2 += 1
                if t == ord('I'):
                    v = struct.unpack('<I', data[p2:p2 + 4])[0]; p2 += 4
                elif t == ord('Y'):
                    v = struct.unpack('<h', data[p2:p2 + 2])[0]; p2 += 2
                elif t == ord('L'):
                    v = struct.unpack('<q', data[p2:p2 + 8])[0]; p2 += 8
                elif t == ord('F'):
                    v = struct.unpack('<f', data[p2:p2 + 4])[0]; p2 += 4
                elif t == ord('D'):
                    v = struct.unpack('<d', data[p2:p2 + 8])[0]; p2 += 8
                elif t == ord('C'):
                    v = data[p2]; p2 += 1
                elif t == ord('S'):
                    l = struct.unpack('<I', data[p2:p2 + 4])[0]
                    v = data[p2 + 4:p2 + 4 + l].decode('utf-8', 'replace'); p2 += 4 + l
                elif t == ord('R'):
                    l = struct.unpack('<I', data[p2:p2 + 4])[0]
                    v = data[p2 + 4:p2 + 4 + l]; p2 += 4 + l
                elif t in (ord('b'), ord('f'), ord('d'), ord('l'), ord('i')):
                    # array: [arrayLength u32][encoding u32][compressedLength u32][data]
                    arr_len = struct.unpack('<I', data[p2:p2 + 4])[0]
                    enc = struct.unpack('<I', data[p2 + 4:p2 + 8])[0]
                    comp = struct.unpack('<I', data[p2 + 8:p2 + 12])[0]
                    v = '<array %s len=%d comp=%d>' % (chr(t), arr_len, comp)
                    p2 += 12 + comp
                else:
                    raise Exception('bad type %r (0x%02x)' % (chr(t), t))
                props.append((chr(t), v))
            collected.append((depth, name, props))
            if end_offset > 0:
                p2 = walk(p2, depth + 1)
                return end_offset
            p = p2
        return p

    walk(pos, 0)
    return collected


def main():
    for path in sys.argv[1:]:
        print('=' * 20, path, '=' * 20)
        nodes = parse_fbx(path)
        # GlobalSettings subtree
        gs_depth = None
        for depth, name, props in nodes:
            if name == 'GlobalSettings':
                gs_depth = depth
                print('  GlobalSettings found at depth', depth)
            if gs_depth is not None and depth <= gs_depth + 1 and depth > gs_depth:
                if name in ('Properties70', 'P', 'UnitScaleFactor', 'OriginalUnitScaleFactor'):
                    print('   ', name, '->', props)
            if gs_depth is not None and depth > gs_depth + 1:
                break
        # also dump top-level Properties70 (document-level) which holds unit props
        for depth, name, props in nodes:
            if name == 'Properties70' and depth == 0:
                for t, v in props:
                    print('   doc-Properties70 prop:', repr(t), repr(v)[:120])
                break


if __name__ == '__main__':
    main()
