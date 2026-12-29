"""Loopback ASR + chat fixtures. No microphone, network services or keys."""
import io
import json
import os
import subprocess
import tempfile
import threading
import wave
from email.parser import BytesParser
from email.policy import default
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path


SECOND = 32000


def fixture(part):
    # First six segments end with a 200 ms pause centered at 57 s.
    if part == 7:
        return b"\x07\x02" * (11 * SECOND // 2)
    return bytes([part, 42]) * (569 * SECOND // 20) + bytes(SECOND // 10)


def block(i):
    return fixture(i) if i == 1 else bytes(SECOND//10) + fixture(i)


class API(BaseHTTPRequestHandler):
    asr = 0
    chat = 0

    def send(self, code, body):
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(json.dumps(body).encode())

    def do_GET(self):
        assert self.path == "/v1/models"
        self.send(200, {"data": [{"id": "test/model"}, {"id": "qwen"}]})

    def do_POST(self):
        raw = self.rfile.read(int(self.headers["Content-Length"]))
        if self.path == "/v1/chat/completions":
            assert self.headers["Content-Type"] == "application/json"
            request = json.loads(raw)
            assert request["model"] == "qwen" and request["stream"] is False
            system, user = request["messages"]
            assert system["role"] == "system" and user["role"] == "user"
            expected = ["привет мир", "текст без правок"] + [
                f"фрагмент {i}" for i in [1, 2, 3, 5, 6, 7]
            ]
            assert user["content"] == expected[API.chat], user
            API.chat += 1
            if user["content"] in ("текст без правок", "фрагмент 5"):
                return self.send(503, {"error": "failed"})
            answer = "Привет, мир!" if API.chat == 1 else user["content"].capitalize()+"."
            return self.send(200, {"choices": [{"message": {"content": answer}, "finish_reason": "stop"}]})
        assert self.path == "/v1/audio/transcriptions"
        header = f"Content-Type: {self.headers['Content-Type']}\r\n\r\n".encode()
        data = BytesParser(policy=default).parsebytes(header + raw)
        parts = {p.get_param("name", header="content-disposition"): p for p in data.iter_parts()}
        assert len(parts) == 4
        for key, value in {"model": "test/model", "language": "ru", "response_format": "json"}.items():
            assert parts[key].get_payload(decode=True).decode() == value
        i = API.asr
        API.asr += 1
        assert parts["file"].get_filename() == ("recording.wav" if i else "preview.wav")
        src = io.BytesIO(parts["file"].get_payload(decode=True))
        frames = [bytes([1])*64000, bytes([1])*64000 + bytes([2])*1600] + [bytes([2])*1600]*3
        attempt = [1, 2, 3, 3, 4, 5, 6, 7]
        with wave.open(src) as wav:
            assert (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) == (16000, 1, 2)
            want = frames[i] if i < 5 else block(attempt[i-5])
            assert wav.readframes(wav.getnframes()) == want, i
        if i in (2, 7):
            return self.send(503, {"error": "failed"})
        texts = ["Промежуточный текст", "Финальная фраза!", "", "привет мир", "текст без правок"]
        text = texts[i] if i < 5 else ("" if attempt[i-5] == 4 else f"фрагмент {attempt[i-5]}")
        self.send(200, {"text": text})


if __name__ == "__main__":
    with HTTPServer(("127.0.0.1", 0), API) as server, tempfile.TemporaryDirectory() as folder:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = f"http://127.0.0.1:{server.server_port}"
        recording = Path(folder) / "fixture.pcm"
        with recording.open("wb") as target:
            for index in range(1, 8):
                target.write(block(index))
        assert recording.stat().st_size > 5 * 60 * SECOND
        env = {**os.environ, "OW_TEST_URL": url, "OW_RECORDING": str(recording)}
        subprocess.run(["out/replay"], env=env, check=True, timeout=60)
        assert API.asr == 13 and API.chat == 8
        server.shutdown()
