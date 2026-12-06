#!/usr/bin/env python3
# NPU vs CPU object detection check: same image, same model, with and without the Teflon delegate.
# Prints the median of N timed runs and the detections (class, score, box) so the two can be compared.
import sys, time, statistics, argparse
import numpy as np
from PIL import Image
from ai_edge_litert.interpreter import Interpreter, load_delegate

ap = argparse.ArgumentParser()
ap.add_argument('model')
ap.add_argument('--image', default='grace_hopper.bmp')
ap.add_argument('--labels', default='coco_labels.txt')
ap.add_argument('--delegate')
ap.add_argument('--threads', type=int, default=4)
ap.add_argument('--runs', type=int, default=20)
a = ap.parse_args()

labels = {}
for n, line in enumerate(open(a.labels)):      # "index name" or one name per line
    p = line.strip().split(maxsplit=1)
    if len(p) == 2 and p[0].isdigit():
        labels[int(p[0])] = p[1]
    elif line.strip():
        labels[n] = line.strip()

dl = [load_delegate(a.delegate)] if a.delegate else None
it = Interpreter(model_path=a.model, experimental_delegates=dl, num_threads=a.threads)
it.allocate_tensors()
inp = it.get_input_details()[0]
h, w = inp['shape'][1], inp['shape'][2]
img = Image.open(a.image).convert('RGB').resize((w, h))
x = np.expand_dims(np.asarray(img, dtype=inp['dtype']), 0)

times = []
for i in range(a.runs + 1):
    it.set_tensor(inp['index'], x)
    t = time.perf_counter(); it.invoke(); dt = (time.perf_counter() - t) * 1000
    if i:                       # first run includes compilation
        times.append(dt)

out = it.get_output_details()
boxes, classes, scores, count = (it.get_tensor(o['index'])[0] for o in out[:4])
print(f"{'NPU' if a.delegate else 'CPU'} {a.model.split('/')[-1]}: median {statistics.median(times):.1f} ms "
      f"(min {min(times):.1f}, {a.runs} runs)")
for i in range(int(count)):
    if scores[i] >= 0.3:
        b = ' '.join(f'{v:.3f}' for v in boxes[i])
        print(f"  {labels.get(int(classes[i]), int(classes[i])):<12} {scores[i]:.3f}  [{b}]")
