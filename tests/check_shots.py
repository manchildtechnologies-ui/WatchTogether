# The plain QRCodeDetector misses some valid codes (OpenCV's own too), so use the Aruco one.
"""Reads the QR codes the app drew and turns its pictures into PNGs."""
import glob, sys, cv2
d = sys.argv[1]
want = ["http://192.168.1.23:41780/#7K2M", "http://10.0.0.2:41781/#0000", "A", "http://255.255.255.255:42035/#ZZZZ"]
bad = 0
for i, w in enumerate(want):
    got = cv2.QRCodeDetectorAruco().detectAndDecode(cv2.imread(f"{d}/qr{i}.pgm"))[0]
    bad += got != w
    print("ok  " if got == w else "FAIL", "QR reads", repr(got))
for f in glob.glob(d + "/*.ppm"):
    cv2.imwrite(f[:-3] + "png", cv2.imread(f))
lobby = cv2.QRCodeDetectorAruco().detectAndDecode(cv2.imread(d + "/2-lobby-host.ppm"))[0]
bad += not lobby.startswith("http://")
print("ok  " if lobby.startswith("http://") else "FAIL", "QR on the lobby screen reads as a link")
sys.exit(bad)
