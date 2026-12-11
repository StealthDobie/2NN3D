"""Write the 300-tick input fixture using the documented v1 wire layout."""
from pathlib import Path
import struct

steps = 300
actions = 3  # Forward, strafe, jump.
with Path(__file__).with_name("push-jump.nnrp").open("wb") as out:
    out.write(struct.pack("<4sIfII", b"NNRP", 1, 1 / 60, actions, steps))
    for tick in range(steps):
        forward = 1.0 if tick < 105 else 0.0
        strafe = 0.75 if 110 <= tick < 210 else 0.0
        pressed = 1 << 2 if tick == 135 else 0
        yaw = 0.25 if tick >= 125 else 0.0
        pitch = -0.125 if 120 <= tick < 230 else 0.0
        out.write(struct.pack("<I5f", pressed, yaw, pitch, forward, strafe, 0.0))
