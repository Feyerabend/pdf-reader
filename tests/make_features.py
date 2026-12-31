#!/usr/bin/env python3
"""Writes features.pdf: one page per group of drawing features."""
import struct, sys, zlib
objs = []
def add(b):
    objs.append(b if isinstance(b, bytes) else b.encode()); return len(objs)
def stream(d, data, flate=True):
    if isinstance(data, str): data = data.encode()
    if flate: data = zlib.compress(data); d += ' /Filter /FlateDecode'
    return add(f'<< {d} /Length {len(data)} >>\nstream\n'.encode() + data + b'\nendstream')
pages_id = add('PLACEHOLDER'); pages = []
def page(content, res, extra=''):
    c = stream('', content)
    pages.append(add(f'<< /Type /Page /Parent {pages_id} 0 R /MediaBox [0 0 400 400] {extra} /Resources << {res} >> /Contents {c} 0 R >>'))
F2 = '<< /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >>'
F3 = f'<< /FunctionType 3 /Domain [0 1] /Bounds [0.5] /Encode [0 1 1 0] /Functions [{F2} {F2}] >>'
f4 = stream('/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]', '{ 2 copy mul 3 1 roll 360 mul sin abs exch }')
# meshes: 16 bit coordinates over 0..400, 8 bit colours
def pt(x, y): return struct.pack('>HH', round(x / 400 * 65535), round(y / 400 * 65535))
def rgb(*c): return bytes(c)
m4 = b''.join(b'\0' + pt(x, y) + rgb(*c) for x, y, c in [(20, 20, (255, 0, 0)), (120, 20, (0, 255, 0)), (70, 120, (0, 0, 255))])
m4 += b'\1' + pt(170, 120) + rgb(255, 255, 0)
m5 = b''.join(pt(200 + 50 * i, 20 + 50 * j) + rgb(80 * i, 100 * j, 200) for j in range(3) for i in range(4))
b6 = [(20, 200), (0, 250), (40, 300), (20, 350), (70, 380), (120, 330), (170, 350), (190, 300), (150, 250), (170, 200), (120, 170), (70, 230)]
m6 = b'\0' + b''.join(pt(*p) for p in b6) + rgb(255, 0, 0) + rgb(0, 255, 0) + rgb(0, 0, 255) + rgb(255, 255, 0)
b7 = [(x + 200, y) for x, y in b6] + [(250, 250), (250, 300), (320, 300), (320, 250)]
m7 = b'\0' + b''.join(pt(*p) for p in b7) + rgb(255, 0, 0) + rgb(0, 255, 0) + rgb(0, 0, 255) + rgb(255, 255, 0)
mesh = '/ColorSpace /DeviceRGB /BitsPerCoordinate 16 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [0 400 0 400 0 1 0 1 0 1]'
M = [stream(f'/ShadingType {t} {mesh} {x}', d) for t, x, d in [(4, '', m4), (5, '/VerticesPerRow 4', m5), (6, '', m6), (7, '', m7)]]
page('q 20 220 160 160 re W n /A sh Q q 220 220 160 160 re W n /R sh Q q 20 20 160 160 re W n /F sh Q q 220 20 160 160 re W n /E sh Q',
     f'''/Shading << /A << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [50 220 150 380] /Function {F3} /Extend [true false] >>
     /R << /ShadingType 3 /ColorSpace /DeviceRGB /Coords [270 300 10 320 300 70] /Function {F2} /Extend [true true] >>
     /F << /ShadingType 1 /ColorSpace /DeviceRGB /Matrix [160 0 0 160 20 20] /Function {f4} 0 R >>
     /E << /ShadingType 3 /ColorSpace /DeviceRGB /Coords [250 60 25 340 140 5] /Function {F2} /Extend [true true] >> >>''')
page('/A sh /B sh /C sh /D sh', '/Shading << ' + ' '.join(f'/{n} {i} 0 R' for n, i in zip('ABCD', M)) + ' >>')
t1 = stream('/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>', '1 0 0 rg 2 2 10 10 re f 0 0 1 RG 0 0 m 20 20 l S')
t2 = stream('/PatternType 1 /PaintType 2 /TilingType 1 /BBox [0 0 14 14] /XStep 10 /YStep 10 /Matrix [0.7 0.7 -0.7 0.7 0 0] /Resources << >>', '5 5 m 13 5 l 9 12 l f')
page('/Pattern cs /T scn 20 220 160 160 re f /U cs 0 0.5 0 /V scn 220 220 160 160 re f /Pattern cs /S scn 100 100 m 180 100 180 20 100 20 c 20 20 20 180 100 100 c f /Pattern CS /S SCN 20 w 1 J 1 j 230 40 m 300 170 l 370 40 l S',
     f'/ColorSpace << /U [/Pattern /DeviceRGB] >> /Pattern << /T {t1} 0 R /V {t2} 0 R /S << /PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [20 0 380 0] /Function {F3} >> >> >>')
modes = 'Normal Multiply Screen Overlay Darken Lighten ColorDodge ColorBurn HardLight SoftLight Difference Exclusion Hue Saturation Color Luminosity'.split()
c = ''
for i, m in enumerate(modes):
    x, y = 10 + 98 * (i % 4), 306 - 98 * (i // 4)
    c += f'q /Normal gs 0.9 0.6 0.2 rg {x} {y} 60 60 re f /{m} gs 0.2 0.5 0.8 rg {x + 25} {y + 25} 60 60 re f Q '
page(c, '/ExtGState << ' + ' '.join(f'/{m} << /BM /{m} >>' for m in modes) + ' >>')
sm = stream('/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Group << /S /Transparency /CS /DeviceGray >> /Resources << /Shading << /G << /ShadingType 2 /ColorSpace /DeviceGray /Coords [20 0 180 0] /Function << /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [1] /N 1 >> >> >> >>', '/G sh')
grp = stream('/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Matrix [1 0 0 1 220 240] /Group << /S /Transparency >> /Resources << >>', '1 0 0 rg 0 0 70 70 re f 0 1 0 rg 30 30 70 70 re f')
page('0 0 0 rg 0 290 400 10 re f q /M gs 0 0 1 rg 20 220 160 160 re f Q q /H gs /X Do Q 0 0.8 0.9 0.1 k 20 120 40 60 re f 1 0 0 0 k 60 120 40 60 re f 0 0 0 1 k 100 120 40 60 re f 1 1 0 0 k 140 120 40 60 re f '
     '/Sep cs 0.5 scn 220 120 60 60 re f /La cs 60 50 -40 scn 290 120 60 60 re f '
     '0 G 4 w [12 6 2 6] 3 d 20 100 m 380 100 l S [] 0 d 12 w 1 J 1 j 30 30 m 60 80 l 90 30 l S 0 J 0 j 120 30 m 150 80 l 180 30 l S 2 J 2 j 210 30 m 240 80 l 270 30 l S 0.1 w 300 20 80 60 re S',
     f'/ExtGState << /M << /SMask << /S /Luminosity /G {sm} 0 R >> >> /H << /ca 0.5 >> >> /XObject << /X {grp} 0 R >> /ColorSpace << /Sep [/Separation /Spot /DeviceCMYK << /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 [0 1 0.5 0] /N 1 >>] /La [/Lab << /WhitePoint [0.9505 1 1.089] /Range [-128 127 -128 127] >>] >>')
idx = stream('/Type /XObject /Subtype /Image /Width 4 /Height 4 /BitsPerComponent 2 /ColorSpace [/Indexed /DeviceRGB 3 <FF000000FF000000FFFFFF00>]', bytes([0x1b, 0x6c, 0xb1, 0xc6]))
alp = stream('/Type /XObject /Subtype /Image /Width 64 /Height 64 /BitsPerComponent 8 /ColorSpace /DeviceGray', bytes(min(255, x * 4) for y in range(64) for x in range(64)))
pic = stream(f'/Type /XObject /Subtype /Image /Width 256 /Height 256 /BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask {alp} 0 R', bytes(v for y in range(256) for x in range(256) for v in (x, y, (x ^ y) & 255)))
page('q 160 0 0 160 20 220 cm /I Do Q 0.8 g 200 200 200 200 re f q 160 0 0 160 220 220 cm /P Do Q q 80 60 -60 80 100 30 cm /P Do Q '
     'q 0.6 0 0.6 rg 160 0 0 160 220 20 cm BI /W 8 /H 8 /IM true /BPC 1 /F /AHx ID 3C42A581A599423C> EI Q',
     f'/XObject << /I {idx} 0 R /P {pic} 0 R >>')
g1 = stream('', '1000 0 0 0 750 750 d1 0 0 750 750 re f'); g2 = stream('', '1000 0 d0 0 1 0 rg 0 0 m 375 750 l 750 0 l f')
t3 = add(f'<< /Type /Font /Subtype /Type3 /FontBBox [0 0 750 750] /FontMatrix [0.001 0 0 0.001 0 0] /CharProcs << /sq {g1} 0 R /tr {g2} 0 R >> /Encoding << /Differences [97 /sq /tr] >> /FirstChar 97 /LastChar 98 /Widths [1000 1000] /Resources << >> >>')
fonts = ' '.join(f'/{k} << /Type /Font /Subtype /Type1 /BaseFont /{n} {e} >>' for k, n, e in [('H', 'Helvetica', '/Encoding /WinAnsiEncoding'), ('T', 'Times-BoldItalic', '/Encoding /WinAnsiEncoding'), ('C', 'Courier', ''), ('S', 'Symbol', ''), ('Z', 'ZapfDingbats', '')])
page(b'BT /H 24 Tf 20 360 Td (Sm\xf6rg\xe5sbord \x80 AV) Tj 0 -34 Td /T 24 Tf (Times \xe9\xfc\xdf) Tj 0 -34 Td /C 24 Tf (Courier 123) Tj 0 -34 Td /S 24 Tf (abgd \\245 \\345) Tj 0 -34 Td /Z 24 Tf (4 H \\250 \\300) Tj 0 -34 Td 1 0 0 rg /Y 24 Tf (abab) Tj ET '
     b'BT 1 0 0 RG 0 0 1 rg 2 Tr 1 w /H 60 Tf 20 130 Td (Stroke) Tj ET q BT 7 Tr /H 80 Tf 80 Tz 20 40 Td (CLIP) Tj ET /A sh Q '
     b'BT 0 Tr 0 g /H 18 Tf 0.7 0.7 -0.7 0.7 280 60 Tm 3 Tc (Rotated) Tj 5 Ts (up) Tj ET',
     f'/Font << {fonts} /Y {t3} 0 R >> /Shading << /A << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [20 0 200 0] /Function {F3} /Extend [true true] >> >>', '/Rotate 90')
objs[pages_id - 1] = f'<< /Type /Pages /Count {len(pages)} /Kids [{" ".join(f"{p} 0 R" for p in pages)}] >>'.encode()
root = add(f'<< /Type /Catalog /Pages {pages_id} 0 R >>')
out = b'%PDF-1.7\n'; offs = []
for i, o in enumerate(objs): offs.append(len(out)); out += b'%d 0 obj\n' % (i + 1) + o + b'\nendobj\n'
x = len(out)
out += b'xref\n0 %d\n0000000000 65535 f \n' % (len(objs) + 1) + b''.join(b'%010d 00000 n \n' % o for o in offs)
out += b'trailer\n<< /Size %d /Root %d 0 R >>\nstartxref\n%d\n%%%%EOF\n' % (len(objs) + 1, root, x)
open(sys.argv[1] if len(sys.argv) > 1 else 'features.pdf', 'wb').write(out)
