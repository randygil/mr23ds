import sys, numpy as np
a = np.fromfile(sys.argv[1], dtype='<i2').reshape(-1, 2).astype(np.float64)
b = np.fromfile(sys.argv[2], dtype='<i2').reshape(-1, 2).astype(np.float64)
W = 0.1
na, nb = int(44100 * W), int(22050 * W)
n = min(len(a) // na, len(b) // nb)
ra = np.sqrt((a[:n * na].reshape(n, na, 2) ** 2).mean(axis=(1, 2)))
rb = np.sqrt((b[:n * nb].reshape(n, nb, 2) ** 2).mean(axis=(1, 2)))
loud = ra > 200
ratio = rb[loud] / ra[loud]
print("windows", n, "loud", int(loud.sum()), "rms full %.0f half %.0f" % (ra.mean(), rb.mean()))
print("ratio half/full: median %.3f p5 %.3f p95 %.3f" % (np.median(ratio), np.percentile(ratio, 5), np.percentile(ratio, 95)))
print("corr of envelopes %.4f" % np.corrcoef(ra, rb)[0, 1])
# waveform match: decimate full by 2 and correlate per window
d = a[::2][:len(b)]
m = min(len(d), len(b))
cs = []
for k in range(0, m - nb, nb):
    x, y = d[k:k + nb, 0], b[k:k + nb, 0]
    if x.std() > 200 and y.std() > 0: cs.append(np.corrcoef(x, y)[0, 1])
cs = np.array(cs)
print("waveform corr: median %.3f p10 %.3f, windows %d" % (np.median(cs), np.percentile(cs, 10), len(cs)))
