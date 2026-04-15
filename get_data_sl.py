import asyncio
import csv
from collections import deque
import json
import os
import queue
import threading
import time
import tkinter as tk
from tkinter import ttk
from datetime import datetime
from typing import Deque, Dict, List, Optional

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
from matplotlib.figure import Figure


DEFAULT_SERVICE_UUID = "000000ff-0000-1000-8000-00805f9b34fb"
DEFAULT_CHAR_UUID = "0000ff01-0000-1000-8000-00805f9b34fb"


def normalize_uuid(value: str) -> str:
    text = value.strip().lower()
    if text.startswith("0x"):
        text = text[2:]
    if len(text) == 4 and all(c in "0123456789abcdef" for c in text):
        return f"0000{text}-0000-1000-8000-00805f9b34fb"
    return text


class BleWorker:
    def __init__(self, event_queue: "queue.Queue[dict]") -> None:
        self.event_queue = event_queue
        self.loop = asyncio.new_event_loop()
        self.thread = threading.Thread(target=self._run_loop, daemon=True)
        self.thread.start()

        self.client: Optional[BleakClient] = None
        self.char_uuid: str = normalize_uuid(DEFAULT_CHAR_UUID)

    def _run_loop(self) -> None:
        asyncio.set_event_loop(self.loop)
        self.loop.run_forever()

    def submit(self, coro):
        return asyncio.run_coroutine_threadsafe(coro, self.loop)

    async def scan(self, timeout: float) -> List[BLEDevice]:
        return await BleakScanner.discover(timeout=timeout)

    async def connect(self, device: BLEDevice, char_uuid: str) -> None:
        if self.client is not None and self.client.is_connected:
            await self.disconnect()

        self.char_uuid = normalize_uuid(char_uuid)
        self.client = BleakClient(device)
        await self.client.connect()

        if not self.client.is_connected:
            raise RuntimeError("Connect failed")

        def on_notify(_: int, data: bytearray) -> None:
            text = bytes(data).decode("utf-8", errors="replace").strip()
            if not text:
                return
            try:
                obj = json.loads(text)
                imu = obj.get("imu", {})
                ypr = obj.get("ypr", {})
                flex = obj.get("flex", {})
                line = (
                    f"ts={obj.get('timestamp')} | "
                    f"imu(ax={imu.get('ax')}, ay={imu.get('ay')}, az={imu.get('az')}, "
                    f"gx={imu.get('gx')}, gy={imu.get('gy')}, gz={imu.get('gz')}) | "
                    f"ypr(yaw={ypr.get('yaw')}, pitch={ypr.get('pitch')}, roll={ypr.get('roll')}) | "
                    f"flex(f1={flex.get('f1')}, f2={flex.get('f2')}, f3={flex.get('f3')}, "
                    f"f4={flex.get('f4')}, f5={flex.get('f5')})"
                )
                self.event_queue.put({"type": "sample", "line": line, "payload": obj})
            except json.JSONDecodeError:
                self.event_queue.put({"type": "log", "line": f"RAW: {text}"})

        await self.client.start_notify(self.char_uuid, on_notify)

    async def disconnect(self) -> None:
        if self.client is None:
            return
        try:
            if self.client.is_connected:
                try:
                    await self.client.stop_notify(self.char_uuid)
                except Exception:
                    pass
                await self.client.disconnect()
        finally:
            self.client = None


class BleAppUI:
    def __init__(self) -> None:
        self.root = tk.Tk()
        self.root.title("ESP32S3 BLE Receiver")
        self.root.geometry("1600x760")

        self.event_queue: "queue.Queue[dict]" = queue.Queue()
        self.worker = BleWorker(self.event_queue)

        self.devices: List[BLEDevice] = []
        self.selected_device: Optional[BLEDevice] = None
        self.connected = False
        self.sample_index = 0
        self.max_points = 100
        self.rx_window_sec = 10.0
        self.rx_timestamps: Deque[float] = deque()

        self.data_dir = "data"
        os.makedirs(self.data_dir, exist_ok=True)
        ts = time.strftime("%Y%m%d_%H%M%S")
        self.train_csv_path = os.path.join(self.data_dir, f"sign_language_samples_{ts}.csv")
        self._train_fp = None
        self._train_writer = None
        self._train_lock = threading.Lock()
        self._open_training_csv()

        self.t_buffer: Deque[int] = deque(maxlen=self.max_points)
        self.flex_buffers: Dict[str, Deque[float]] = {
            "f1": deque(maxlen=self.max_points),
            "f2": deque(maxlen=self.max_points),
            "f3": deque(maxlen=self.max_points),
            "f4": deque(maxlen=self.max_points),
            "f5": deque(maxlen=self.max_points),
        }
        self.acc_buffers: Dict[str, Deque[float]] = {
            "ax": deque(maxlen=self.max_points),
            "ay": deque(maxlen=self.max_points),
            "az": deque(maxlen=self.max_points),
        }
        self.gyro_buffers: Dict[str, Deque[float]] = {
            "gx": deque(maxlen=self.max_points),
            "gy": deque(maxlen=self.max_points),
            "gz": deque(maxlen=self.max_points),
        }
        self.ypr_buffers: Dict[str, Deque[float]] = {
            "yaw": deque(maxlen=self.max_points),
            "pitch": deque(maxlen=self.max_points),
            "roll": deque(maxlen=self.max_points),
        }
        
        self.y_bounds: Dict[str, List[Optional[float]]] = {
            "flex": [None, None],
            "acc": [None, None],
            "gyro": [None, None],
            "ypr": [None, None],
        }
        self.plot_dirty = False

        self._build_ui()
        self._build_plot()
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)
        self.root.after(120, self._poll_events)
        self.root.after(200, self._refresh_plot)

    def _build_ui(self) -> None:
        top = ttk.Frame(self.root, padding=10)
        top.pack(fill=tk.X)

        ttk.Label(top, text="Scan timeout (s):").grid(row=0, column=0, sticky="w")
        self.scan_timeout_var = tk.StringVar(value="6")
        ttk.Entry(top, textvariable=self.scan_timeout_var, width=8).grid(row=0, column=1, padx=(4, 12))

        ttk.Label(top, text="Char UUID:").grid(row=0, column=2, sticky="w")
        self.char_uuid_var = tk.StringVar(value=DEFAULT_CHAR_UUID)
        ttk.Entry(top, textvariable=self.char_uuid_var, width=40).grid(row=0, column=3, padx=(4, 12))

        ttk.Label(top, text="Training label:").grid(row=1, column=0, sticky="w", pady=(6, 0))
        self.train_label_var = tk.StringVar(value="label")
        ttk.Entry(top, textvariable=self.train_label_var, width=18).grid(row=1, column=1, sticky="w", padx=(4, 12), pady=(6, 0))

        self.scan_btn = ttk.Button(top, text="Scan", command=self._scan)
        self.scan_btn.grid(row=0, column=4, padx=4)

        self.connect_btn = ttk.Button(top, text="Connect", command=self._connect_selected)
        self.connect_btn.grid(row=0, column=5, padx=4)

        self.disconnect_btn = ttk.Button(top, text="Disconnect", command=self._disconnect)
        self.disconnect_btn.grid(row=0, column=6, padx=4)

        self.status_var = tk.StringVar(value="Status: Idle")
        ttk.Label(top, textvariable=self.status_var).grid(row=1, column=0, columnspan=7, sticky="w", pady=(8, 0))

        self.rx_rate_var = tk.StringVar(value="RX(10s): 0 msg | Freq: 0.00 Hz")
        ttk.Label(top, textvariable=self.rx_rate_var).grid(row=2, column=0, columnspan=7, sticky="w", pady=(4, 0))

        mid = ttk.Frame(self.root, padding=(10, 0, 10, 8))
        mid.pack(fill=tk.BOTH, expand=True)

        left = ttk.LabelFrame(mid, text="BLE Devices")
        left.pack(side=tk.LEFT, fill=tk.Y, expand=False)

        self.device_list = tk.Listbox(left, height=18, width=28)
        self.device_list.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=8, pady=8)
        self.device_list.bind("<<ListboxSelect>>", self._on_select_device)

        sb = ttk.Scrollbar(left, orient=tk.VERTICAL, command=self.device_list.yview)
        sb.pack(side=tk.RIGHT, fill=tk.Y, pady=8)
        self.device_list.config(yscrollcommand=sb.set)

        right = ttk.Frame(mid)
        right.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=(10, 0))

        plot_box = ttk.LabelFrame(right, text="Realtime Charts")
        plot_box.pack(fill=tk.BOTH, expand=True)
        self.plot_host = plot_box

        log_box = ttk.LabelFrame(right, text="Incoming BLE Messages")
        log_box.pack(fill=tk.BOTH, expand=True, pady=(8, 0))

        self.log_text = tk.Text(log_box, wrap=tk.WORD, state=tk.DISABLED, height=10)
        self.log_text.pack(fill=tk.BOTH, expand=True, padx=8, pady=8)

    def _build_plot(self) -> None:
        fig = Figure(figsize=(14.0, 3.6), dpi=100)
        self.ax_flex = fig.add_subplot(141)
        self.ax_acc = fig.add_subplot(142)
        self.ax_gyro = fig.add_subplot(143)
        self.ax_ypr = fig.add_subplot(144)

        self.ax_flex.set_title("Flex Sensors")
        self.ax_acc.set_title("Accelerometer")
        self.ax_gyro.set_title("Gyroscope")
        self.ax_ypr.set_title("Yaw Pitch Roll")
        
        for ax in (self.ax_flex, self.ax_acc, self.ax_gyro, self.ax_ypr):
            ax.set_xlabel("Samples")

        self.flex_lines = {
            "f1": self.ax_flex.plot([], [], label="F1")[0],
            "f2": self.ax_flex.plot([], [], label="F2")[0],
            "f3": self.ax_flex.plot([], [], label="F3")[0],
            "f4": self.ax_flex.plot([], [], label="F4")[0],
            "f5": self.ax_flex.plot([], [], label="F5")[0],
        }

        self.acc_lines = {
            "ax": self.ax_acc.plot([], [], label="AX")[0],
            "ay": self.ax_acc.plot([], [], label="AY")[0],
            "az": self.ax_acc.plot([], [], label="AZ")[0],
        }

        self.gyro_lines = {
            "gx": self.ax_gyro.plot([], [], label="GX")[0],
            "gy": self.ax_gyro.plot([], [], label="GY")[0],
            "gz": self.ax_gyro.plot([], [], label="GZ")[0],
        }
        
        self.ypr_lines = {
            "yaw": self.ax_ypr.plot([], [], label="Yaw")[0],
            "pitch": self.ax_ypr.plot([], [], label="Pitch")[0],
            "roll": self.ax_ypr.plot([], [], label="Roll")[0],
        }

        self.ax_flex.legend(loc="upper right", ncol=1, fontsize=7)
        self.ax_acc.legend(loc="upper right", ncol=1, fontsize=7)
        self.ax_gyro.legend(loc="upper right", ncol=1, fontsize=7)
        self.ax_ypr.legend(loc="upper right", ncol=1, fontsize=7)

        for axis in (self.ax_flex, self.ax_acc, self.ax_gyro, self.ax_ypr):
            axis.grid(True, alpha=0.3)
            axis.set_xlim(0, self.max_points - 1)

        fig.tight_layout()

        self.canvas = FigureCanvasTkAgg(fig, master=self.plot_host)
        self.canvas.draw()
        self.canvas.get_tk_widget().pack(fill=tk.BOTH, expand=True, padx=6, pady=6)

    def _append_log(self, text: str) -> None:
        self.log_text.config(state=tk.NORMAL)
        self.log_text.insert(tk.END, text + "\n")
        self.log_text.see(tk.END)
        self.log_text.config(state=tk.DISABLED)

    def _open_training_csv(self) -> None:
        with self._train_lock:
            if self._train_fp is not None:
                return

            is_new = not os.path.exists(self.train_csv_path)
            self._train_fp = open(self.train_csv_path, "a", newline="", encoding="utf-8")
            self._train_writer = csv.writer(self._train_fp)

            if is_new:
                self._train_writer.writerow([
                    "ts_iso",
                    "sample_index",
                    "label",
                    "ax",
                    "ay",
                    "az",
                    "gx",
                    "gy",
                    "gz",
                    "yaw",
                    "pitch",
                    "roll",
                    "f1",
                    "f2",
                    "f3",
                    "f4",
                    "f5",
                    "raw_json",
                ])
                self._train_fp.flush()

    def _close_training_csv(self) -> None:
        with self._train_lock:
            try:
                if self._train_fp is not None:
                    self._train_fp.flush()
                    self._train_fp.close()
            finally:
                self._train_fp = None
                self._train_writer = None

    def _write_training_sample(self, payload: dict) -> None:
        imu = payload.get("imu", {})
        ypr = payload.get("ypr", {})
        flex = payload.get("flex", {})

        row = [
            datetime.now().isoformat(timespec="milliseconds"),
            self.sample_index,
            (self.train_label_var.get() or "label").strip() or "label",
            self._to_float(imu.get("ax")),
            self._to_float(imu.get("ay")),
            self._to_float(imu.get("az")),
            self._to_float(imu.get("gx")),
            self._to_float(imu.get("gy")),
            self._to_float(imu.get("gz")),
            self._to_float(ypr.get("yaw")),
            self._to_float(ypr.get("pitch")),
            self._to_float(ypr.get("roll")),
            self._to_float(flex.get("f1")),
            self._to_float(flex.get("f2")),
            self._to_float(flex.get("f3")),
            self._to_float(flex.get("f4")),
            self._to_float(flex.get("f5")),
            json.dumps(payload, separators=(",", ":")),
        ]

        with self._train_lock:
            if self._train_fp is None or self._train_writer is None:
                self._open_training_csv()
            self._train_writer.writerow(row)
            self._train_fp.flush()

    @staticmethod
    def _to_float(value, default: float = 0.0) -> float:
        try:
            return float(value)
        except (TypeError, ValueError):
            return default

    def _set_status(self, text: str) -> None:
        self.status_var.set(f"Status: {text}")

    def _register_rx_message(self) -> None:
        now = time.monotonic()
        self.rx_timestamps.append(now)
        self._prune_rx_window(now)
        self._update_rx_rate_label()

    def _prune_rx_window(self, now: Optional[float] = None) -> None:
        if now is None:
            now = time.monotonic()
        cutoff = now - self.rx_window_sec
        while self.rx_timestamps and self.rx_timestamps[0] < cutoff:
            self.rx_timestamps.popleft()

    def _update_rx_rate_label(self) -> None:
        count_10s = len(self.rx_timestamps)
        freq_hz = count_10s / self.rx_window_sec
        self.rx_rate_var.set(f"RX(10s): {count_10s} msg | Freq: {freq_hz:.2f} Hz")

    def _update_y_bounds(self, key: str, values: List[float]) -> None:
        if not values:
            return

        bounds = self.y_bounds.get(key)
        if bounds is None:
            return

        min_val = min(values)
        max_val = max(values)

        if bounds[0] is None or min_val < bounds[0]:
            bounds[0] = min_val
        if bounds[1] is None or max_val > bounds[1]:
            bounds[1] = max_val

    def _axis_limits_from_bounds(self, key: str) -> Optional[tuple]:
        bounds = self.y_bounds.get(key)
        if bounds is None:
            return None

        y_min, y_max = bounds
        if y_min is None or y_max is None:
            return None

        if y_max <= y_min:
            pad = 1.0 if y_max == 0.0 else abs(y_max) * 0.05
            return (y_min - pad, y_max + pad)

        span = y_max - y_min
        pad = span * 0.05
        return (y_min - pad, y_max + pad)

    def _append_sample(self, payload: dict) -> None:
        imu = payload.get("imu", {})
        ypr = payload.get("ypr", {})
        flex = payload.get("flex", {})

        self.sample_index += 1
        self.t_buffer.append(self.sample_index)

        flex_vals = [self._to_float(flex.get(key)) for key in ("f1", "f2", "f3", "f4", "f5")]
        for index, key in enumerate(("f1", "f2", "f3", "f4", "f5")):
            self.flex_buffers[key].append(flex_vals[index])
        self._update_y_bounds("flex", flex_vals)

        acc_vals = [self._to_float(imu.get(key)) for key in ("ax", "ay", "az")]
        for index, key in enumerate(("ax", "ay", "az")):
            self.acc_buffers[key].append(acc_vals[index])
        self._update_y_bounds("acc", acc_vals)

        gyro_vals = [self._to_float(imu.get(key)) for key in ("gx", "gy", "gz")]
        for index, key in enumerate(("gx", "gy", "gz")):
            self.gyro_buffers[key].append(gyro_vals[index])
        self._update_y_bounds("gyro", gyro_vals)
        
        ypr_vals = [self._to_float(ypr.get(key)) for key in ("yaw", "pitch", "roll")]
        for index, key in enumerate(("yaw", "pitch", "roll")):
            self.ypr_buffers[key].append(ypr_vals[index])
        self._update_y_bounds("ypr", ypr_vals)

        self._write_training_sample(payload)

        self.plot_dirty = True

    def _refresh_plot(self) -> None:
        if self.plot_dirty and len(self.t_buffer) > 1:
            x = list(self.t_buffer)

            for key, line in self.flex_lines.items():
                line.set_data(x, list(self.flex_buffers[key]))
            for key, line in self.acc_lines.items():
                line.set_data(x, list(self.acc_buffers[key]))
            for key, line in self.gyro_lines.items():
                line.set_data(x, list(self.gyro_buffers[key]))
            for key, line in self.ypr_lines.items():
                line.set_data(x, list(self.ypr_buffers[key]))

            x_end = x[-1]
            x_start = max(0, x_end - self.max_points + 1)

            self.ax_flex.set_xlim(x_start, x_start + self.max_points - 1)
            self.ax_acc.set_xlim(x_start, x_start + self.max_points - 1)
            self.ax_gyro.set_xlim(x_start, x_start + self.max_points - 1)
            self.ax_ypr.set_xlim(x_start, x_start + self.max_points - 1)

            flex_ylim = self._axis_limits_from_bounds("flex")
            acc_ylim = self._axis_limits_from_bounds("acc")
            gyro_ylim = self._axis_limits_from_bounds("gyro")
            
            if flex_ylim is not None:
                self.ax_flex.set_ylim(*flex_ylim)
            if acc_ylim is not None:
                self.ax_acc.set_ylim(*acc_ylim)
            if gyro_ylim is not None:
                self.ax_gyro.set_ylim(*gyro_ylim)
                
            self.ax_ypr.set_ylim(-180, 180)

            self.canvas.draw_idle()
            self.plot_dirty = False

        self.root.after(200, self._refresh_plot)

    def _scan(self) -> None:
        try:
            timeout = float(self.scan_timeout_var.get().strip())
        except ValueError:
            self._append_log("Invalid scan timeout")
            return

        self._set_status("Scanning...")
        self.scan_btn.config(state=tk.DISABLED)

        future = self.worker.submit(self.worker.scan(timeout))

        def on_done() -> None:
            self.scan_btn.config(state=tk.NORMAL)
            try:
                devices = future.result()
            except Exception as ex:
                self._set_status("Scan failed")
                self._append_log(f"Scan error: {ex}")
                return

            self.devices = devices
            self.device_list.delete(0, tk.END)
            for dev in devices:
                label = f"{dev.name or '(no-name)'} | {dev.address}"
                self.device_list.insert(tk.END, label)

            self._set_status(f"Scan done ({len(devices)} device(s))")

        self.root.after(80, lambda: self._wait_future(future, on_done))

    def _on_select_device(self, _: object) -> None:
        sel = self.device_list.curselection()
        if not sel:
            self.selected_device = None
            return
        idx = sel[0]
        if 0 <= idx < len(self.devices):
            self.selected_device = self.devices[idx]

    def _connect_selected(self) -> None:
        if self.selected_device is None:
            self._append_log("Select one BLE device first")
            return

        char_uuid = normalize_uuid(self.char_uuid_var.get())
        dev = self.selected_device
        self._set_status(f"Connecting {dev.address} ...")
        self.connect_btn.config(state=tk.DISABLED)

        future = self.worker.submit(self.worker.connect(dev, char_uuid))

        def on_done() -> None:
            self.connect_btn.config(state=tk.NORMAL)
            try:
                future.result()
            except Exception as ex:
                self.connected = False
                self._set_status("Connect failed")
                self._append_log(f"Connect error: {ex}")
                return

            self.connected = True
            self._set_status(f"Connected: {dev.name or '(no-name)'} | {dev.address}")
            self._append_log("Notification enabled")

        self.root.after(80, lambda: self._wait_future(future, on_done))

    def _disconnect(self) -> None:
        self._set_status("Disconnecting...")
        future = self.worker.submit(self.worker.disconnect())

        def on_done() -> None:
            try:
                future.result()
            except Exception as ex:
                self._append_log(f"Disconnect error: {ex}")
            self.connected = False
            self._set_status("Disconnected")

        self.root.after(80, lambda: self._wait_future(future, on_done))

    def _wait_future(self, future, callback) -> None:
        if future.done():
            callback()
        else:
            self.root.after(80, lambda: self._wait_future(future, callback))

    def _poll_events(self) -> None:
        self._prune_rx_window()
        self._update_rx_rate_label()

        while True:
            try:
                event = self.event_queue.get_nowait()
            except queue.Empty:
                break

            type_name = event.get("type")
            if type_name == "sample":
                line = event.get("line", "")
                payload = event.get("payload", {})
                self._register_rx_message()
                self._append_log(line)
                if isinstance(payload, dict):
                    self._append_sample(payload)
            elif type_name == "log":
                self._append_log(event.get("line", ""))

        self.root.after(120, self._poll_events)

    def _on_close(self) -> None:
        future = self.worker.submit(self.worker.disconnect())
        try:
            future.result(timeout=2.0)
        except Exception:
            pass

        self._close_training_csv()

        self.worker.loop.call_soon_threadsafe(self.worker.loop.stop)
        self.root.destroy()

    def run(self) -> None:
        self.root.mainloop()


if __name__ == "__main__":
    BleAppUI().run()