import asyncio
import csv
from collections import deque
import json
import os
import queue
import shutil
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk
from datetime import datetime
from typing import Deque, Dict, List, Optional

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
from matplotlib.figure import Figure


DEFAULT_SERVICE_UUID = "000000ff-0000-1000-8000-00805f9b34fb"
DEFAULT_CHAR_UUID = "0000ff01-0000-1000-8000-00805f9b34fb"
FLEX_KEYS = ("f1", "f2", "f3", "f4", "f5")
ACC_KEYS = ("ax", "ay", "az")
GYRO_KEYS = ("gx", "gy", "gz")
YPR_KEYS = ("yaw", "pitch", "roll")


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
        self.is_recording = False
        self.sample_index = 0
        self.max_points = 100
        self.rx_window_sec = 10.0
        self.rx_timestamps: Deque[float] = deque()
        self.view_mode = "live"
        self.recorded_window_size = self.max_points
        self.recorded_view_start = 0
        self.recorded_total_samples = 0
        self.record_seek_text = tk.StringVar(value="Recorded seek: --")
        self.has_recorded_data = False

        self.recorded_series: Dict[str, List[float]] = {
            "f1": [],
            "f2": [],
            "f3": [],
            "f4": [],
            "f5": [],
            "ax": [],
            "ay": [],
            "az": [],
            "gx": [],
            "gy": [],
            "gz": [],
            "yaw": [],
            "pitch": [],
            "roll": [],
        }

        self.export_dir = "export"
        os.makedirs(self.export_dir, exist_ok=True)
        self.export_start_frame = tk.StringVar(value="0")
        self.export_end_frame = tk.StringVar(value="100")
        self.export_window_frames = tk.StringVar(value="50")
        self.export_overlap_frames = tk.StringVar(value="25")
        self.export_label = tk.StringVar(value="label")
        self.export_use_imu = tk.BooleanVar(value=True)
        self.export_use_ypr = tk.BooleanVar(value=True)
        self.export_use_flex = tk.BooleanVar(value=True)
        self.export_sample_dt = tk.StringVar(value="Total frames: 0")
        self.export_seq_count = tk.StringVar(value="Frames/window: n/a")
        self.export_file_count = tk.StringVar(value="Files: 0")

        self.data_dir = "data"
        os.makedirs(self.data_dir, exist_ok=True)
        self.train_csv_path: Optional[str] = None
        self._train_fp = None
        self._train_writer = None
        self._train_lock = threading.Lock()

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
        self.export_start_frame.trace_add("write", self._on_export_options_changed)
        self.export_end_frame.trace_add("write", self._on_export_options_changed)
        self.export_window_frames.trace_add("write", self._on_export_options_changed)
        self.export_overlap_frames.trace_add("write", self._on_export_options_changed)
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

        ttk.Label(top, text="Load CSV:").grid(row=1, column=2, sticky="w", pady=(6, 0))
        self.load_csv_var = tk.StringVar(value="")
        ttk.Entry(top, textvariable=self.load_csv_var, width=40).grid(row=1, column=3, sticky="w", padx=(4, 12), pady=(6, 0))

        self.browse_load_btn = ttk.Button(top, text="Browse", command=self._browse_load_csv)
        self.browse_load_btn.grid(row=1, column=4, padx=4, pady=(6, 0))

        self.load_btn = ttk.Button(top, text="Load", command=self._load_recorded_data)
        self.load_btn.grid(row=1, column=5, padx=4, pady=(6, 0))

        self.scan_btn = ttk.Button(top, text="Scan", command=self._scan)
        self.scan_btn.grid(row=0, column=4, padx=4)

        self.conn_btn = ttk.Button(top, text="Connect", command=self._toggle_connection)
        self.conn_btn.grid(row=0, column=5, padx=4)

        self.record_btn = ttk.Button(top, text="Record Live", command=self._toggle_recording)
        self.record_btn.grid(row=0, column=6, padx=4)

        self.status_var = tk.StringVar(value="Status: Idle")
        ttk.Label(top, textvariable=self.status_var).grid(row=2, column=0, columnspan=7, sticky="w", pady=(8, 0))

        self.record_status_var = tk.StringVar(value="Record/Live: OFF")
        ttk.Label(top, textvariable=self.record_status_var).grid(row=3, column=0, columnspan=7, sticky="w", pady=(4, 0))

        self.rx_rate_var = tk.StringVar(value="RX(10s): 0 msg | Freq: 0.00 Hz")
        ttk.Label(top, textvariable=self.rx_rate_var).grid(row=4, column=0, columnspan=7, sticky="w", pady=(4, 0))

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

        seek_box = ttk.LabelFrame(right, text="Recorded Seek")
        seek_box.pack(fill=tk.X, pady=(8, 0))

        self.seek_slider = tk.Scale(
            seek_box,
            from_=0,
            to=0,
            orient=tk.HORIZONTAL,
            resolution=1,
            label="Recorded Seek (sample)",
            command=self._on_seek_slide,
            state=tk.DISABLED,
        )
        self.seek_slider.pack(fill=tk.X, padx=8, pady=(4, 0))

        ttk.Label(seek_box, textvariable=self.record_seek_text).pack(fill=tk.X, padx=8, pady=(2, 6))

        export_box = ttk.LabelFrame(right, text="Export Training Data")
        export_box.pack(fill=tk.X, pady=(8, 0))

        ttk.Label(export_box, text="Start frame:").grid(row=0, column=0, sticky="w", padx=(8, 4), pady=(6, 0))
        ttk.Entry(export_box, textvariable=self.export_start_frame, width=7).grid(row=0, column=1, sticky="w", pady=(6, 0))

        ttk.Label(export_box, text="End frame:").grid(row=0, column=2, sticky="w", padx=(10, 4), pady=(6, 0))
        ttk.Entry(export_box, textvariable=self.export_end_frame, width=7).grid(row=0, column=3, sticky="w", pady=(6, 0))

        ttk.Label(export_box, text="Window frames:").grid(row=0, column=4, sticky="w", padx=(10, 4), pady=(6, 0))
        ttk.Entry(export_box, textvariable=self.export_window_frames, width=7).grid(row=0, column=5, sticky="w", pady=(6, 0))

        ttk.Label(export_box, text="Overlap frames:").grid(row=0, column=6, sticky="w", padx=(10, 4), pady=(6, 0))
        ttk.Entry(export_box, textvariable=self.export_overlap_frames, width=7).grid(row=0, column=7, sticky="w", pady=(6, 0))

        self.chk_export_imu = ttk.Checkbutton(
            export_box,
            text="IMU",
            variable=self.export_use_imu,
            command=self._on_export_options_changed,
        )
        self.chk_export_imu.grid(row=1, column=0, sticky="w", padx=(8, 0), pady=(6, 0))

        self.chk_export_ypr = ttk.Checkbutton(
            export_box,
            text="YPR",
            variable=self.export_use_ypr,
            command=self._on_export_options_changed,
        )
        self.chk_export_ypr.grid(row=1, column=1, sticky="w", pady=(6, 0))

        self.chk_export_flex = ttk.Checkbutton(
            export_box,
            text="Flex",
            variable=self.export_use_flex,
            command=self._on_export_options_changed,
        )
        self.chk_export_flex.grid(row=1, column=2, sticky="w", pady=(6, 0))

        ttk.Label(export_box, text="Label:").grid(row=1, column=3, sticky="w", padx=(10, 4), pady=(6, 0))
        ttk.Entry(export_box, textvariable=self.export_label, width=12).grid(row=1, column=4, sticky="w", pady=(6, 0))

        self.export_btn = ttk.Button(export_box, text="Export", command=self._export_training_data)
        self.export_btn.grid(row=1, column=5, sticky="w", padx=(10, 0), pady=(6, 0))

        ttk.Label(export_box, textvariable=self.export_sample_dt).grid(row=2, column=0, columnspan=2, sticky="w", padx=(8, 0), pady=(6, 6))
        ttk.Label(export_box, textvariable=self.export_seq_count).grid(row=2, column=2, columnspan=3, sticky="w", padx=(8, 0), pady=(6, 6))
        ttk.Label(export_box, textvariable=self.export_file_count).grid(row=2, column=5, columnspan=3, sticky="w", padx=(8, 0), pady=(6, 6))

        log_box = ttk.LabelFrame(right, text="Incoming BLE Messages")
        log_box.pack(fill=tk.BOTH, expand=True, pady=(8, 0))

        log_scroll = ttk.Scrollbar(log_box, orient=tk.VERTICAL)
        log_scroll.pack(side=tk.RIGHT, fill=tk.Y, padx=(0, 8), pady=8)

        self.log_text = tk.Text(log_box, wrap=tk.WORD, state=tk.DISABLED, height=10)
        self.log_text.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=(8, 0), pady=8)
        self.log_text.configure(yscrollcommand=log_scroll.set)
        log_scroll.configure(command=self.log_text.yview)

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

            if not self.train_csv_path:
                raise RuntimeError("Training CSV path is not set")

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
        if not self.is_recording:
            return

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

        if self._train_fp is None or self._train_writer is None:
            self._open_training_csv()

        with self._train_lock:
            self._train_writer.writerow(row)
            self._train_fp.flush()

    def _update_record_status(self) -> None:
        if self.is_recording:
            self.record_status_var.set("Record/Live: ON")
            self.record_btn.config(text="Stop Live")
        else:
            self.record_status_var.set("Record/Live: OFF")
            self.record_btn.config(text="Record Live")

    def _toggle_recording(self) -> None:
        if self.is_recording:
            self.is_recording = False
            self._close_training_csv()
            self._update_record_status()
            self._append_log("Recording stopped")
            return

        if not self.connected:
            self._append_log("Connect to BLE device before recording")
            return

        ts = time.strftime("%Y%m%d_%H%M%S")
        self.train_csv_path = os.path.join(self.data_dir, f"sign_language_samples_{ts}.csv")
        self.load_csv_var.set(self.train_csv_path)

        self._switch_to_live_view(announce=False)
        self._clear_chart_data()
        self.plot_dirty = True

        try:
            self._open_training_csv()
        except Exception as ex:
            self._append_log(f"Could not start recording: {ex}")
            return

        self.is_recording = True
        self._update_record_status()
        self._append_log(f"Recording started: {self.train_csv_path}")

    def _switch_to_live_view(self, announce: bool = True) -> None:
        self.view_mode = "live"
        self.recorded_view_start = 0
        self.recorded_total_samples = 0
        self.has_recorded_data = False
        self.recorded_window_size = self.max_points
        self.seek_slider.configure(from_=0, to=0, state=tk.DISABLED)
        self._update_seek_status()
        self._update_export_preview()
        self.plot_dirty = True
        if announce:
            self._append_log("Switched to live view")

    def _update_seek_status(self) -> None:
        if self.view_mode != "recorded" or self.recorded_total_samples <= 0:
            self.record_seek_text.set("Recorded seek: --")
            return

        start_index = self.recorded_view_start + 1
        end_index = min(self.recorded_total_samples, self.recorded_view_start + self.recorded_window_size)
        self.record_seek_text.set(
            f"Recorded seek: {start_index}-{end_index} / {self.recorded_total_samples} samples"
        )

    def _on_seek_slide(self, value: str) -> None:
        try:
            self.recorded_view_start = int(float(value))
        except (TypeError, ValueError):
            return

        if self.view_mode == "recorded":
            self._update_seek_status()
            self.plot_dirty = True

    def _enable_recorded_view(self, sample_count: int) -> None:
        self.view_mode = "recorded"
        self.recorded_total_samples = sample_count

        if sample_count <= 0:
            self.recorded_window_size = self.max_points
            self.seek_slider.configure(from_=0, to=0, state=tk.DISABLED)
            self.recorded_view_start = 0
            self._update_seek_status()
            return

        if sample_count > 1:
            self.recorded_window_size = min(self.max_points, max(2, int(sample_count * 0.6)))
        else:
            self.recorded_window_size = 1

        max_start = max(0, sample_count - self.recorded_window_size)
        slider_state = tk.NORMAL if sample_count > 0 else tk.DISABLED
        self.seek_slider.configure(from_=0, to=max_start, state=slider_state)
        self.seek_slider.set(0)
        self.recorded_view_start = 0

        if max_start <= 0:
            self._append_log("Recorded data is short; seek range is limited")

        self._update_seek_status()
        self.plot_dirty = True

    def _browse_load_csv(self) -> None:
        csv_path = filedialog.askopenfilename(
            title="Select recorded data CSV",
            initialdir=self.data_dir,
            filetypes=[("CSV files", "*.csv"), ("All files", "*.*")],
        )
        if csv_path:
            self.load_csv_var.set(csv_path)

    def _clear_chart_data(self) -> None:
        self.sample_index = 0
        self.t_buffer.clear()

        for buffers in (self.flex_buffers, self.acc_buffers, self.gyro_buffers, self.ypr_buffers):
            for key in buffers:
                buffers[key].clear()

        for key in self.y_bounds:
            self.y_bounds[key][0] = None
            self.y_bounds[key][1] = None

    def _load_recorded_data(self) -> None:
        if self.is_recording:
            self._toggle_recording()

        csv_path = (self.load_csv_var.get() or "").strip()
        if not csv_path:
            self._append_log("Please choose a CSV file to load")
            return

        if not os.path.isfile(csv_path):
            self._append_log(f"CSV file not found: {csv_path}")
            return

        loaded_series: Dict[str, List[float]] = {
            "f1": [],
            "f2": [],
            "f3": [],
            "f4": [],
            "f5": [],
            "ax": [],
            "ay": [],
            "az": [],
            "gx": [],
            "gy": [],
            "gz": [],
            "yaw": [],
            "pitch": [],
            "roll": [],
        }
        required_columns = (
            "ax", "ay", "az", "gx", "gy", "gz", "yaw", "pitch", "roll", "f1", "f2", "f3", "f4", "f5"
        )

        try:
            with open(csv_path, "r", newline="", encoding="utf-8") as csv_fp:
                reader = csv.DictReader(csv_fp)
                if reader.fieldnames is None:
                    raise ValueError("CSV has no header")

                missing = [name for name in required_columns if name not in reader.fieldnames]
                if missing:
                    raise ValueError(f"Missing column(s): {', '.join(missing)}")

                for row in reader:
                    for key in required_columns:
                        loaded_series[key].append(self._to_float(row.get(key)))
        except Exception as ex:
            self._append_log(f"Load failed: {ex}")
            return

        sample_count = len(loaded_series["ax"])
        if sample_count == 0:
            self._append_log("CSV has no data rows")
            return

        self._clear_chart_data()
        self.recorded_series = loaded_series
        self.has_recorded_data = True
        self.export_start_frame.set("0")
        self.export_end_frame.set(str(sample_count))
        self._enable_recorded_view(sample_count)
        self._update_export_preview()

        self.plot_dirty = True
        self._set_status(f"Loaded {sample_count} sample(s)")
        self._append_log(f"Loaded recorded data: {csv_path}")

    def _on_export_options_changed(self, *_: object) -> None:
        self._update_export_preview()

    def _update_export_preview(self) -> None:
        if not self.has_recorded_data:
            self.export_sample_dt.set("Total frames: 0")
            self.export_seq_count.set("Frames/window: n/a")
            self.export_file_count.set("Files: 0")
            return

        total_frames = self.recorded_total_samples
        self.export_sample_dt.set(f"Total frames: {total_frames}")

        start_frame = self._parse_int(self.export_start_frame.get(), 0)
        end_frame = self._parse_int(self.export_end_frame.get(), total_frames)
        window_frames = self._parse_int(self.export_window_frames.get(), 0)
        overlap_frames = self._parse_int(self.export_overlap_frames.get(), 0)

        if window_frames > 0:
            self.export_seq_count.set(f"Frames/window: {window_frames}")
        else:
            self.export_seq_count.set("Frames/window: n/a")

        if start_frame < 0 or end_frame <= start_frame:
            self.export_file_count.set("Files: 0")
            return

        if end_frame > total_frames:
            end_frame = total_frames

        if window_frames <= 0 or overlap_frames < 0 or overlap_frames >= window_frames:
            self.export_file_count.set("Files: 0")
            return

        stride = window_frames - overlap_frames
        range_len = end_frame - start_frame
        if range_len < window_frames:
            self.export_file_count.set("Files: 0")
            return

        count = int((range_len - window_frames) / stride) + 1
        self.export_file_count.set(f"Files: {count}")

    def _selected_export_keys(self) -> List[str]:
        keys: List[str] = []
        if self.export_use_imu.get():
            keys.extend(("ax", "ay", "az", "gx", "gy", "gz"))
        if self.export_use_ypr.get():
            keys.extend(YPR_KEYS)
        if self.export_use_flex.get():
            keys.extend(FLEX_KEYS)
        return keys

    def _export_training_data(self) -> None:
        if not self.has_recorded_data or self.recorded_total_samples <= 0:
            self._append_log("Load recorded CSV first to export")
            return

        selected_keys = self._selected_export_keys()
        if not selected_keys:
            self._append_log("Select at least one export group (IMU/YPR/Flex)")
            return

        total_frames = self.recorded_total_samples
        start_frame = self._parse_int(self.export_start_frame.get(), 0)
        end_frame = self._parse_int(self.export_end_frame.get(), total_frames)
        window_frames = self._parse_int(self.export_window_frames.get(), 0)
        overlap_frames = self._parse_int(self.export_overlap_frames.get(), 0)
        label = (self.export_label.get() or "label").strip()
        label = "".join(char for char in label if char.isalnum() or char in ("-", "_")) or "label"

        if start_frame < 0:
            self._append_log("Start frame must be >= 0")
            return
        if end_frame > total_frames:
            end_frame = total_frames
        if end_frame <= start_frame:
            self._append_log("End frame must be greater than start frame")
            return
        if window_frames <= 0:
            self._append_log("Window frames must be > 0")
            return
        if overlap_frames < 0 or overlap_frames >= window_frames:
            self._append_log("Overlap frames must be >= 0 and < window frames")
            return

        stride = window_frames - overlap_frames
        range_len = end_frame - start_frame
        if range_len < window_frames:
            self._append_log("Selected frame range is smaller than window size")
            return

        # Check if label directory already exists
        out_dir = os.path.join(self.export_dir, label)
        start_index = 0
        
        if os.path.exists(out_dir):
            # Directory exists, ask user what to do
            response = messagebox.askyesnocancel(
                "Label Exists",
                f"Label '{label}' already exists.\n\n"
                "Yes = Replace (overwrite existing files)\n"
                "No = Continue Writing (append to existing files)",
                icon=messagebox.QUESTION
            )
            
            if response is None:  # Cancel
                self._append_log("Export cancelled")
                return
            elif response:  # Replace
                try:
                    shutil.rmtree(out_dir)
                    self._append_log(f"Removed existing label directory: {label}")
                except Exception as ex:
                    self._append_log(f"Failed to remove existing directory: {ex}")
                    return
                start_index = 0
            else:  # Continue Writing
                start_index = self._get_next_sample_number(out_dir, label)
                self._append_log(f"Continue writing from sample {start_index + 1}")

        exported = 0
        window_start = start_frame
        max_start = end_frame - window_frames
        while window_start <= max_start:
            self._export_training_window(window_start, window_frames, selected_keys, label, start_index + exported)
            exported += 1
            window_start += stride

        self._append_log(f"Exported {exported} window(s) to {self.export_dir}")
        if exported > 0:
            messagebox.showinfo("Export", f"Export complete: {exported} file(s)")

    def _export_training_window(
        self,
        window_start: int,
        window_frames: int,
        selected_keys: List[str],
        label: str,
        index: int,
    ) -> None:
        out_dir = os.path.join(self.export_dir, label)
        os.makedirs(out_dir, exist_ok=True)
        out_path = os.path.join(out_dir, f"{label}.sample{index + 1}.csv")

        headers = ["timestamp"] + selected_keys
        with open(out_path, "w", newline="", encoding="utf-8") as fp:
            writer = csv.writer(fp)
            writer.writerow(headers)
            for offset in range(window_frames):
                row = [offset]
                frame_index = window_start + offset
                for key in selected_keys:
                    row.append(f"{self.recorded_series[key][frame_index]:.3f}")
                writer.writerow(row)

    def _get_next_sample_number(self, out_dir: str, label: str) -> int:
        """
        Find the highest existing sample number in the directory.
        Returns the next sample number to use (0-indexed).
        """
        if not os.path.exists(out_dir):
            return 0

        max_sample_num = 0
        prefix = f"{label}.sample"
        suffix = ".csv"
        
        try:
            for filename in os.listdir(out_dir):
                if filename.startswith(prefix) and filename.endswith(suffix):
                    # Extract sample number from filename like "label.sampleN.csv"
                    try:
                        sample_str = filename[len(prefix):-len(suffix)]
                        sample_num = int(sample_str)
                        max_sample_num = max(max_sample_num, sample_num)
                    except (ValueError, IndexError):
                        continue
        except Exception as ex:
            self._append_log(f"Warning: Could not read directory {out_dir}: {ex}")
            return 0

        # Return the next index to use (so sample5 exists, next would be 5)
        return max_sample_num

    @staticmethod
    def _parse_int(value: str, default: int) -> int:
        try:
            return int(value)
        except (TypeError, ValueError):
            return default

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

    def _append_sample(self, payload: dict, write_training: bool = True) -> None:
        imu = payload.get("imu", {})
        ypr = payload.get("ypr", {})
        flex = payload.get("flex", {})

        self.sample_index += 1
        self.t_buffer.append(self.sample_index)

        flex_vals = [self._to_float(flex.get(key)) for key in FLEX_KEYS]
        for index, key in enumerate(FLEX_KEYS):
            self.flex_buffers[key].append(flex_vals[index])
        self._update_y_bounds("flex", flex_vals)

        acc_vals = [self._to_float(imu.get(key)) for key in ACC_KEYS]
        for index, key in enumerate(ACC_KEYS):
            self.acc_buffers[key].append(acc_vals[index])
        self._update_y_bounds("acc", acc_vals)

        gyro_vals = [self._to_float(imu.get(key)) for key in GYRO_KEYS]
        for index, key in enumerate(GYRO_KEYS):
            self.gyro_buffers[key].append(gyro_vals[index])
        self._update_y_bounds("gyro", gyro_vals)
        
        ypr_vals = [self._to_float(ypr.get(key)) for key in YPR_KEYS]
        for index, key in enumerate(YPR_KEYS):
            self.ypr_buffers[key].append(ypr_vals[index])
        self._update_y_bounds("ypr", ypr_vals)

        if write_training:
            self._write_training_sample(payload)

        self.plot_dirty = True

    @staticmethod
    def _limits_from_values(values: List[float]) -> Optional[tuple]:
        if not values:
            return None

        y_min = min(values)
        y_max = max(values)

        if y_max <= y_min:
            pad = 1.0 if y_max == 0.0 else abs(y_max) * 0.05
            return (y_min - pad, y_max + pad)

        span = y_max - y_min
        pad = span * 0.05
        return (y_min - pad, y_max + pad)

    def _draw_recorded_plot(self) -> None:
        if self.recorded_total_samples <= 0:
            return

        start = max(0, self.recorded_view_start)
        end = min(self.recorded_total_samples, start + self.recorded_window_size)
        if end <= start:
            return

        x = list(range(start + 1, end + 1))

        for key, line in self.flex_lines.items():
            line.set_data(x, self.recorded_series[key][start:end])
        for key, line in self.acc_lines.items():
            line.set_data(x, self.recorded_series[key][start:end])
        for key, line in self.gyro_lines.items():
            line.set_data(x, self.recorded_series[key][start:end])
        for key, line in self.ypr_lines.items():
            line.set_data(x, self.recorded_series[key][start:end])

        x_start = x[0]
        x_end = x[-1]
        if x_end <= x_start:
            x_end = x_start + 1

        self.ax_flex.set_xlim(x_start, x_end)
        self.ax_acc.set_xlim(x_start, x_end)
        self.ax_gyro.set_xlim(x_start, x_end)
        self.ax_ypr.set_xlim(x_start, x_end)

        flex_vals: List[float] = []
        for key in FLEX_KEYS:
            flex_vals.extend(self.recorded_series[key][start:end])

        acc_vals: List[float] = []
        for key in ACC_KEYS:
            acc_vals.extend(self.recorded_series[key][start:end])

        gyro_vals: List[float] = []
        for key in GYRO_KEYS:
            gyro_vals.extend(self.recorded_series[key][start:end])

        flex_ylim = self._limits_from_values(flex_vals)
        acc_ylim = self._limits_from_values(acc_vals)
        gyro_ylim = self._limits_from_values(gyro_vals)

        if flex_ylim is not None:
            self.ax_flex.set_ylim(*flex_ylim)
        if acc_ylim is not None:
            self.ax_acc.set_ylim(*acc_ylim)
        if gyro_ylim is not None:
            self.ax_gyro.set_ylim(*gyro_ylim)
        self.ax_ypr.set_ylim(-180, 180)

        self._update_seek_status()
        self.canvas.draw_idle()

    def _refresh_plot(self) -> None:
        if self.plot_dirty and self.view_mode == "recorded":
            self._draw_recorded_plot()
            self.plot_dirty = False
        elif self.plot_dirty and self.view_mode == "live" and len(self.t_buffer) > 1 and self.is_recording:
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
        elif self.plot_dirty and self.view_mode == "live" and not self.is_recording:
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

    def _toggle_connection(self) -> None:
        if self.connected:
            self._disconnect()
        else:
            self._connect_selected()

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
        self.conn_btn.config(state=tk.DISABLED)

        future = self.worker.submit(self.worker.connect(dev, char_uuid))

        def on_done() -> None:
            self.conn_btn.config(state=tk.NORMAL)
            try:
                future.result()
            except Exception as ex:
                self.connected = False
                self.conn_btn.config(text="Connect")
                self._set_status("Connect failed")
                self._append_log(f"Connect error: {ex}")
                return

            self.connected = True
            self.conn_btn.config(text="Disconnect")
            self._set_status(f"Connected: {dev.name or '(no-name)'} | {dev.address}")
            self._append_log("Notification enabled")

        self.root.after(80, lambda: self._wait_future(future, on_done))

    def _disconnect(self) -> None:
        if self.is_recording:
            self.is_recording = False
            self._close_training_csv()
            self._update_record_status()

        self._set_status("Disconnecting...")
        self.conn_btn.config(state=tk.DISABLED)
        future = self.worker.submit(self.worker.disconnect())

        def on_done() -> None:
            try:
                future.result()
            except Exception as ex:
                self._append_log(f"Disconnect error: {ex}")
            self.connected = False
            self.conn_btn.config(state=tk.NORMAL)
            self.conn_btn.config(text="Connect")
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
                if self.is_recording and self.view_mode == "live" and isinstance(payload, dict):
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