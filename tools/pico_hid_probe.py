import time
import usb_cdc
import usb_hid

from adafruit_hid.keyboard import Keyboard
from adafruit_hid.keycode import Keycode
from adafruit_hid.mouse import Mouse

VERSION = "alttabc-hid-probe/4"
HOLD_SAFETY_TIMEOUT = 3.0
REPORT_INTERVAL_SECONDS = 0.008
serial = usb_cdc.data
keyboard = Keyboard(usb_hid.devices)
mouse = Mouse(usb_hid.devices)
buffer = bytearray()
held_keys = set()
held_buttons = set()
last_command_at = time.monotonic()

KEYS = {
    "CTRL": Keycode.CONTROL, "SHIFT": Keycode.SHIFT,
    "ALT": Keycode.ALT, "LALT": Keycode.ALT, "RALT": Keycode.RIGHT_ALT,
    "TAB": Keycode.TAB, "ESCAPE": Keycode.ESCAPE, "GUI": Keycode.GUI,
    "R": Keycode.R, "B": Keycode.B, "D": Keycode.D,
    "S": Keycode.S, "T": Keycode.T, "C": Keycode.C,
    "F10": Keycode.F10, "F11": Keycode.F11, "F12": Keycode.F12,
    "F13": Keycode.F13, "F14": Keycode.F14, "F15": Keycode.F15,
}
BUTTONS = {
    "LBUTTON": Mouse.LEFT_BUTTON, "RBUTTON": Mouse.RIGHT_BUTTON,
    "MBUTTON": Mouse.MIDDLE_BUTTON,
}

def reply(text):
    serial.write((text + "\n").encode("utf-8"))

def release_all():
    keyboard.release_all()
    mouse.release_all()
    held_keys.clear()
    held_buttons.clear()

def run_step(step):
    fields = step.split(":")
    operation = fields[0]
    argument = fields[1] if len(fields) > 1 else ""
    if operation == "KD":
        keyboard.press(KEYS[argument])
        held_keys.add(argument)
        time.sleep(REPORT_INTERVAL_SECONDS)
    elif operation == "KU":
        keyboard.release(KEYS[argument])
        held_keys.discard(argument)
        time.sleep(REPORT_INTERVAL_SECONDS)
    elif operation == "S":
        milliseconds = int(argument)
        if milliseconds < 0 or milliseconds > 1000:
            raise ValueError("S must be between 0 and 1000 ms")
        time.sleep(milliseconds / 1000)
    else:
        raise ValueError("unknown batch step " + step)

def execute(line):
    global last_command_at
    parts = line.strip().upper().split()
    if not parts:
        return
    last_command_at = time.monotonic()
    command = parts[0]
    try:
        if command == "PING":
            reply("PONG " + VERSION)
        elif command == "STATUS":
            reply("STATUS KEYS=" + str(len(held_keys)) + " BUTTONS=" + str(len(held_buttons)))
        elif command == "RESET":
            release_all()
            reply("OK RESET")
        elif command == "RUN" and len(parts) >= 3:
            run_id = parts[1]
            steps = " ".join(parts[2:]).split(";")
            trace = []
            started = int(time.monotonic() * 1000)
            for index, step in enumerate(steps):
                trace.append(str(index) + ":" + str(int(time.monotonic() * 1000)) + ":" + step)
                run_step(step)
            ended = int(time.monotonic() * 1000)
            reply("DONE " + run_id + " START=" + str(started) + " END=" + str(ended) +
                  " TRACE=" + ",".join(trace))
        elif command in ("KEY_DOWN", "KEY_UP") and len(parts) == 2:
            key = KEYS[parts[1]]
            if command == "KEY_DOWN":
                keyboard.press(key)
                held_keys.add(parts[1])
            else:
                keyboard.release(key)
                held_keys.discard(parts[1])
            reply("OK " + line.strip())
        elif command in ("MOUSE_DOWN", "MOUSE_UP") and len(parts) == 2:
            button = BUTTONS[parts[1]]
            if command == "MOUSE_DOWN":
                mouse.press(button)
                held_buttons.add(parts[1])
            else:
                mouse.release(button)
                held_buttons.discard(parts[1])
            reply("OK " + line.strip())
        elif command == "MOVE" and len(parts) in (3, 4):
            wheel = int(parts[3]) if len(parts) == 4 else 0
            mouse.move(x=int(parts[1]), y=int(parts[2]), wheel=wheel)
            reply("OK " + line.strip())
        elif command == "SLEEP" and len(parts) == 2:
            milliseconds = int(parts[1])
            if milliseconds < 0 or milliseconds > 1000:
                raise ValueError("SLEEP must be between 0 and 1000 ms")
            time.sleep(milliseconds / 1000)
            reply("OK " + line.strip())
        else:
            reply("ERR UNKNOWN " + line.strip())
    except Exception as error:
        release_all()
        reply("ERR " + type(error).__name__ + " " + str(error))

release_all()
reply("READY " + VERSION)
while True:
    waiting = serial.in_waiting
    if waiting:
        buffer.extend(serial.read(waiting))
        while b"\n" in buffer:
            raw_line, _, remainder = buffer.partition(b"\n")
            buffer = bytearray(remainder)
            execute(raw_line.decode("utf-8").rstrip("\r"))
    if (held_keys or held_buttons) and time.monotonic() - last_command_at >= HOLD_SAFETY_TIMEOUT:
        release_all()
        reply("SAFETY RELEASE")
    time.sleep(0.001)
