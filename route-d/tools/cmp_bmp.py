
import struct, sys
import numpy as np

def read_bmp(p):
    d = open(p,'rb').read()
    off = struct.unpack_from('<I', d, 10)[0]
    w = struct.unpack_from('<i', d, 18)[0]
    h = struct.unpack_from('<i', d, 22)[0]
    bpp = struct.unpack_from('<H', d, 28)[0]
    stride = ((w*bpp//8)+3)&~3
    a = np.frombuffer(d[off:off+stride*h], dtype=np.uint8).reshape(h, stride)[:, :w*(bpp//8)]
    a = a.reshape(h, w, bpp//8)[::-1]
    return a[:, :, :3].astype(np.float32)

a = read_bmp(sys.argv[1]); b = read_bmp(sys.argv[2])
print("shape", a.shape, b.shape)
d = a - b
mse = float((d*d).mean())
print("mean_abs=%.3f rms=%.3f max=%.1f" % (np.abs(d).mean(), mse**0.5, np.abs(d).max()))
print("psnr=%.2f dB" % (20*np.log10(255.0/(mse**0.5))))
print("corr=%.6f" % float(np.corrcoef(a.ravel(), b.ravel())[0,1]))
print("mean_a=%.2f mean_b=%.2f" % (a.mean(), b.mean()))
print("pct>8=%.4f%%  pct>32=%.5f%%" % (100*(np.abs(d).max(axis=2)>8).mean(), 100*(np.abs(d).max(axis=2)>32).mean()))
