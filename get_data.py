import asyncio
from collections import deque
import json
import queue
import threading
import tkinter as tk
from tkinter import ttk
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
				flex = obj.get("flex", {})
				line = (
					f"ts={obj.get('timestamp')} | "
					f"imu(ax={imu.get('ax')}, ay={imu.get('ay')}, az={imu.get('az')}, "
					f"gx={imu.get('gx')}, gy={imu.get('gy')}, gz={imu.get('gz')}) | "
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
		self.root.geometry("1480x760")

		self.event_queue: "queue.Queue[dict]" = queue.Queue()
		self.worker = BleWorker(self.event_queue)

		self.devices: List[BLEDevice] = []
		self.selected_device: Optional[BLEDevice] = None
		self.connected = False
		self.sample_index = 0
		self.max_points = 100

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

		self.scan_btn = ttk.Button(top, text="Scan", command=self._scan)
		self.scan_btn.grid(row=0, column=4, padx=4)

		self.connect_btn = ttk.Button(top, text="Connect", command=self._connect_selected)
		self.connect_btn.grid(row=0, column=5, padx=4)

		self.disconnect_btn = ttk.Button(top, text="Disconnect", command=self._disconnect)
		self.disconnect_btn.grid(row=0, column=6, padx=4)

		self.status_var = tk.StringVar(value="Status: Idle")
		ttk.Label(top, textvariable=self.status_var).grid(row=1, column=0, columnspan=7, sticky="w", pady=(8, 0))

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

		self.log_text = tk.Text(log_box, wrap=tk.WORD, state=tk.DISABLED)
		self.log_text.pack(fill=tk.BOTH, expand=True, padx=8, pady=8)

	def _build_plot(self) -> None:
		fig = Figure(figsize=(10.2, 3.6), dpi=100)
		self.ax_flex = fig.add_subplot(131)
		self.ax_acc = fig.add_subplot(132)
		self.ax_gyro = fig.add_subplot(133)

		self.ax_flex.set_title("Flex Sensors")
		self.ax_acc.set_title("IMU Accelerometer")
		self.ax_gyro.set_title("IMU Gyroscope")
		self.ax_flex.set_xlabel("Samples")
		self.ax_acc.set_xlabel("Samples")
		self.ax_gyro.set_xlabel("Samples")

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

		self.ax_flex.legend(loc="upper right", ncol=1, fontsize=7)
		self.ax_acc.legend(loc="upper right", ncol=1, fontsize=7)
		self.ax_gyro.legend(loc="upper right", ncol=1, fontsize=7)

		for axis in (self.ax_flex, self.ax_acc, self.ax_gyro):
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

	def _set_status(self, text: str) -> None:
		self.status_var.set(f"Status: {text}")

	@staticmethod
	def _to_float(value, default: float = 0.0) -> float:
		try:
			return float(value)
		except (TypeError, ValueError):
			return default

	def _append_sample(self, payload: dict) -> None:
		imu = payload.get("imu", {})
		flex = payload.get("flex", {})

		self.sample_index += 1
		self.t_buffer.append(self.sample_index)

		for key in ("f1", "f2", "f3", "f4", "f5"):
			self.flex_buffers[key].append(self._to_float(flex.get(key)))

		for key in ("ax", "ay", "az"):
			self.acc_buffers[key].append(self._to_float(imu.get(key)))

		for key in ("gx", "gy", "gz"):
			self.gyro_buffers[key].append(self._to_float(imu.get(key)))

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

			x_end = x[-1]
			x_start = max(0, x_end - self.max_points + 1)

			for axis in (self.ax_flex, self.ax_acc, self.ax_gyro):
				axis.set_xlim(x_start, x_start + self.max_points - 1)
				axis.relim()
				axis.autoscale_view(scalex=False, scaley=True)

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
		while True:
			try:
				event = self.event_queue.get_nowait()
			except queue.Empty:
				break

			type_name = event.get("type")
			if type_name == "sample":
				line = event.get("line", "")
				payload = event.get("payload", {})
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

		self.worker.loop.call_soon_threadsafe(self.worker.loop.stop)
		self.root.destroy()

	def run(self) -> None:
		self.root.mainloop()


if __name__ == "__main__":
	BleAppUI().run()
