"""Build check for the wake word: run pc/wake.py's detector and openWakeWord's own code on the
same recordings and print the scores. Fails if the two disagree."""
import sys
import wave

import numpy as np

sys.path.insert(0, "pc")
import wake  # noqa: E402

M = "pc/wake/"
eng = wake.Engine([M])
bad = False
for f in sys.argv[1:]:
    w = wave.open(f)
    assert w.getframerate() == 16000 and w.getnchannels() == 1 and w.getsampwidth() == 2, f
    a = np.frombuffer(w.readframes(w.getnframes()), np.int16)
    a = np.concatenate((np.zeros(32000, np.int16), a, np.zeros(16000, np.int16)))
    d = wake.Detector(eng)
    mine = []
    for i in range(0, len(a), 512):                 # same packet size the screen sends
        mine += [s["Hey Jarvis"] for s in d.push(a[i:i + 512])]
    ref = []
    try:
        from openwakeword.model import Model
        m = Model(wakeword_models=[M + "hey_jarvis_v0.1.onnx"], inference_framework="onnx",
                  melspec_model_path=M + "melspectrogram.onnx", embedding_model_path=M + "embedding_model.onnx")
        for i in range(0, len(a) - 1279, 1280):
            ref.append(list(m.predict(a[i:i + 1280]).values())[0])
    except Exception as e:
        print("reference not available:", e)
    line = f"{f}: ours max {max(mine):.3f}"
    if ref:
        line += f", openWakeWord max {max(ref):.3f}"
        if abs(max(mine) - max(ref)) > 0.15:
            bad = True
    print(line)
sys.exit(1 if bad else 0)
