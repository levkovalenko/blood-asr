"""Drive a real hotkey in a disposable Windows session. No user's microphone or credentials."""
import ctypes as c
from ctypes import wintypes as w
from email.parser import BytesParser
from email.policy import default
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
import wave

assert os.environ.get("RUNNER_ENVIRONMENT") == "github-hosted"
# Hosted Windows pipes default to cp1252, including with python -u.
sys.stdout.reconfigure(encoding="utf-8")
sys.stderr.reconfigure(encoding="utf-8")
u=c.WinDLL("user32", use_last_error=True)
def api(name, result, *args):
    f=getattr(u,name)
    f.restype=result
    f.argtypes=args
    return f
find=api("FindWindowW",w.HWND,w.LPCWSTR,w.LPCWSTR)
ctrl=api("GetDlgItem",w.HWND,w.HWND,c.c_int)
send=api("SendMessageW",c.c_ssize_t,w.HWND,w.UINT,w.WPARAM,w.LPARAM)
post=api("PostMessageW",w.BOOL,w.HWND,w.UINT,w.WPARAM,w.LPARAM)
visible=api("IsWindowVisible",w.BOOL,w.HWND)
foreground=api("GetForegroundWindow",w.HWND)
focus=api("SetForegroundWindow",w.BOOL,w.HWND)
key=api("keybd_event",None,w.BYTE,w.BYTE,w.DWORD,c.c_size_t)
def txt(h):
    value=c.create_unicode_buffer(1024)
    if h: send(h,13,1024,c.addressof(value))
    return value.value
def fill(h,id,text):
    box=ctrl(h,id)
    buf=c.create_unicode_buffer(text)
    assert box and send(box,12,0,c.addressof(buf)),id
    assert txt(box)==text,(id,txt(box))
def wait(label,fn,timeout=8):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        val=fn()
        if val:
            print("PASS:",label,flush=True)
            return val
        if client.poll() is not None: raise RuntimeError(f"Exited {client.returncode:#x} at {label}")
        time.sleep(.05)
    print("Foreground:",ascii(txt(foreground())),"Recorder:",ascii(txt(ctrl(home,610))),flush=True)
    print("Details:",ascii(txt(ctrl(foreground(),410))),ascii(txt(ctrl(foreground(),503))),flush=True)
    info=Path(os.environ["LOCALAPPDATA"])/"BloodASR"/"dictation.log"
    if info.exists(): print(info.read_text("ascii")[-480:],flush=True)
    raise RuntimeError("timeout at "+label)
def chord(*keys):
    for k in keys:
        key(k,0,0,0)
    for k in reversed(keys):
        key(k,0,2,0)

def dialog(title):
    h=find("#32770",title)
    return h if h and visible(h) else None

def shortcut(): chord(17,18,32)

calls=[]
scenario=[]
recordings=[]
file_parts=[]
checkpoint_parts=[]
file_run=False
file_barrier=threading.Event()
def process_stats(proc):
    class Stats(c.Structure):
        _fields_=[("cb",w.DWORD),("faults",w.DWORD),("peak",c.c_size_t),("ws",c.c_size_t),("pad",c.c_size_t*6)]
    data=Stats()
    data.cb=c.sizeof(data)
    assert c.WinDLL("psapi").GetProcessMemoryInfo(w.HANDLE(int(proc._handle)),c.byref(data),data.cb)
    return (round(data.ws/1048576,2),round(data.peak/1048576,2))
class Server(BaseHTTPRequestHandler):
    def send_json(self,obj):
        body=json.dumps(obj,ensure_ascii=False).encode()
        self.send_response(200)
        self.send_header("Content-Type","application/json")
        self.send_header("Content-Length",str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def do_GET(self):
        assert self.path=="/v1/models"
        self.send_json({"data":[{"id":"test-whisper"}]})
    def do_POST(self):
        body=self.rfile.read(int(self.headers["Content-Length"]))
        if self.path=="/v1/chat/completions":
            req=json.loads(body)
            assert req["model"]=="test-editor"
            if len(req["messages"])==3:
                assert "initial selection" in req["messages"][1]["content"] and "outside" not in body.decode()
                assert "uppercase" in req["messages"][2]["content"]
                self.send_json({"choices":[{"message":{"content":"INITIAL SELECTION"},"finish_reason":"stop"}]})
                return
            if req["messages"][1]["content"].strip()=="проверим результат":
                time.sleep(.6)
                self.send_json({"choices":[{"message":{"content":"Проверим результат."},"finish_reason":"stop"}]})
                return
            assert req["messages"][1]["content"]=="Проверка связи."
            self.send_json({"choices":[{"message":{"content":"OK"},"finish_reason":"stop"}]})
            return
        assert self.path=="/v1/audio/transcriptions"
        hdr=f"Content-Type: {self.headers['Content-Type']}\r\n\r\n".encode()
        parts={p.get_param("name",header="content-disposition"):p for p in BytesParser(policy=default).parsebytes(hdr+body).iter_parts()}
        assert parts["model"].get_payload(decode=True)==b"test-whisper"
        assert parts["language"].get_payload(decode=True)==b"en"
        assert parts["response_format"].get_payload(decode=True)==b"json"
        name=parts["file"].get_filename()
        with wave.open(io.BytesIO(parts["file"].get_payload(decode=True))) as f:
            assert f.getframerate()==16000 and f.getsampwidth()==2 and f.getnchannels()==1
            pcm=f.readframes(f.getnframes())
        if len(pcm)==32000 and not any(pcm):
            self.send_json({"text":""})
            return
        if file_run=="multi" and name=="recording.wav":
            self.send_json({"text":"First" if pcm[0]==1 else "Second"})
            return
        if file_run in ("interrupt","resume") and name=="recording.wav":
            part=1+len(checkpoint_parts)
            if part==2 and file_run=="interrupt":
                self.send_response(503)
                self.end_headers()
                return
            checkpoint_parts.append(pcm)
            self.send_json({"text":f"Part {part}"})
            return
        if file_run and name=="recording.wav":
            part=1+len(file_parts)
            file_parts.append(pcm)
            if part==3: file_barrier.set()
            if part==1: assert file_barrier.wait(6),"missing concurrent requests"
            if part==2: time.sleep(.28)
            self.send_json({"text":f"Part {part}"})
            return
        if scenario and name=="recording.wav":
            recordings.append(pcm)
            tag=scenario.pop(0)
            assert len(pcm)>=3200 and any(pcm)
            if tag=="fail":
                self.send_response(503)
                self.end_headers()
                return
            if tag=="slow": time.sleep(1.2)
            self.send_json({"text":tag+" "})
            return
        assert len(pcm)>=(40000 if name=="preview.wav" else 64000) and any(pcm)
        print("WinHTTP received",name,len(pcm),flush=True)
        if name=="preview.wav" and human_pcm:
            with decoder_lock:
                partial=np.frombuffer(pcm,dtype=np.int16).astype(np.float32)/32768
                text="".join(s.text for s in whisper.transcribe(partial)).strip()
            print("Whisper preview:",ascii(text),flush=True)
        elif name=="preview.wav":
            text="Промежуточный текст"
        elif whisper:
            samples=np.frombuffer(pcm,dtype=np.int16).astype(np.float32)/32768
            with decoder_lock:
                text="".join(s.text for s in whisper.transcribe(samples)).strip()
            print("Whisper result:",text,flush=True)
            if human_pcm:
                assert "country" in text.lower() and "ask" in text.lower(),text
                assert pcm.startswith(human_pcm), "recorded words cut off"
                print("PASS: human speech reached Whisper without dropping samples",flush=True)
            else:
                assert "fox" in text.lower() or "dog" in text.lower(),text
        else: text="Проверка распознавания речи."
        calls.append((name,text))
        self.send_json({"text":text,"usage":{"type":"duration","seconds":len(pcm)//32000}})

whisper=None
human_pcm=None
decoder_lock=threading.Lock()
if Path("ggml-tiny.en.bin").exists():
    import numpy as np
    from pywhispercpp.model import Model
    whisper=Model("ggml-tiny.en.bin",language="en",n_threads=2,print_progress=False,print_realtime=False)
with ThreadingHTTPServer(("127.0.0.1",0),Server) as http:
    threading.Thread(target=http.serve_forever,daemon=True).start()
    client=subprocess.Popen([str(Path("dictation-test.exe").resolve())])
    home=None
    try:
        home=wait("dashboard",lambda:find("BloodASRHome",None))
        panel=find("OWLiteWindow","BloodASR")
        post(ctrl(home,612),245,0,0)
        dlg=wait("Settings button",lambda:dialog("BloodASR    /    Настройки"))
        assert visible(ctrl(dlg,428)) and visible(ctrl(dlg,429))
        fault=Path("winmm-error.test")
        try:
            for code,detail in [(1,"классических"),(4,"занят"),(6,"Звук Windows"),(32,"16 кГц")]:
                fault.write_bytes(bytes([code]))
                send(ctrl(dlg,421),245,0,0)
                notice=txt(ctrl(dlg,410))
                assert detail in notice and f"WinMM {code})" in notice,notice
                assert not calls and txt(ctrl(dlg,421))=="Проверить микрофон"
            print("PASS: unknown WinMM, busy device, driver and unsupported format stay distinct")
        finally:
            fault.unlink(missing_ok=True)
        assert post(ctrl(dlg,421),245,0,0)
        wait("microphone capture started",lambda:txt(ctrl(dlg,421))=="Остановить")
        wait("microphone level",lambda:send(ctrl(dlg,422),0x408,0,0)>0)
        post(ctrl(dlg,421),245,0,0)
        wait("local mic test",lambda:"Сигнал есть" in txt(ctrl(dlg,410)))
        assert not calls
        send(ctrl(dlg,426),241,1,0)
        if not whisper:
            post(ctrl(dlg,425),245,0,0)
            picker=wait("explicit Push-to-Talk settings",lambda:dialog("Клавиши диктовки"))
            assert send(ctrl(picker,412),0x147,0,0)==1
            focus(picker)
            time.sleep(.15)
            key(120,0,0,0)
            wait("capture F9 from dedicated button",lambda:txt(ctrl(picker,406))=="F9")
            key(120,0,2,0)
            wait("auto save F9 on release",lambda:not visible(picker))
            wait("F9 on settings and dashboard",lambda:"F9" in txt(ctrl(dlg,425)) and "F9" in txt(ctrl(home,620)))
        post(ctrl(dlg,431),245,0,0)
        wait("switch to server settings",lambda:visible(ctrl(dlg,201)))
        fill(dlg,201,f"http://127.0.0.1:{http.server_port}/v1")
        fill(dlg,203,"en")
        send(ctrl(dlg,208),241,1,0)
        post(ctrl(dlg,209),245,0,0)
        wait("GET models via Windows",lambda:"Список получен" in txt(ctrl(dlg,410)) and txt(ctrl(dlg,202))=="test-whisper")
        send(ctrl(dlg,202),0x14f,0,0)
        post(ctrl(dlg,210),245,0,0)
        wait("ASR test WAV",lambda:txt(ctrl(dlg,410)).startswith("ASR отвечает"))
        fill(dlg,301,f"http://127.0.0.1:{http.server_port}/v1")
        fill(dlg,302,"test-editor")
        send(ctrl(dlg,308),241,1,0)
        post(ctrl(dlg,310),245,0,0)
        wait("LLM test POST",lambda:txt(ctrl(dlg,410)).startswith("LLM отвечает"))
        send(ctrl(dlg,306),241,0,0)
        post(ctrl(dlg,1),245,0,0)
        wait("Save settings",lambda:not visible(dlg))
        assert not visible(panel)
        # Regression: start while the app itself is active, with focus in search.
        focus(home)
        rect=w.RECT()
        bounds=api("GetWindowRect",w.BOOL,w.HWND,c.POINTER(w.RECT))
        def click(control,parent=None):
            # Recovery restarts the app, invalidating the original dashboard handle.
            if parent is None:
                parent=home
            assert bounds(ctrl(parent,control),c.byref(rect))
            at((rect.left+rect.right)//2,(rect.top+rect.bottom)//2)
        def at(x,y):
            assert u.SetCursorPos(x,y)
            time.sleep(.1)
            u.mouse_event(2,0,0,0,0)
            time.sleep(.08)
            u.mouse_event(4,0,0,0,0)
        click(613)
        for k in (17,18,32):
            key(k,0,0,0)
        wait("shortcut from inside BloodASR",lambda:visible(panel),3)
        # Opening the input is a visible phase of its own.
        wait("microphone ready before key repeat",lambda:txt(ctrl(home,610))=="Завершить",3)
        getdc=api("GetDC",w.HDC,w.HWND)
        releasedc=api("ReleaseDC",c.c_int,w.HWND,w.HDC)
        pixel=c.WinDLL("gdi32").GetPixel
        pixel.argtypes=[w.HDC,c.c_int,c.c_int]
        pixel.restype=w.DWORD
        def stable_record(seconds,repeat=False):
            deadline=time.monotonic()+seconds
            samples=0
            worst=0
            while time.monotonic()<deadline:
                start=time.monotonic()
                if repeat: key(32,0,0,0)
                assert visible(panel),"panel disappeared"
                assert txt(ctrl(home,610))=="Завершить",("recording interrupted",samples,ascii(txt(ctrl(home,610))))
                dc=getdc(panel)
                try:
                    background=pixel(dc,16,75)
                    assert bounds(panel,c.byref(rect))
                    stop_color=pixel(dc,rect.right-rect.left-127,24)
                finally:
                    releasedc(panel,dc)
                assert background==0x221a20,hex(background)
                assert stop_color in (0x421fbf,0x5a39ec),hex(stop_color)
                worst=max(worst,time.monotonic()-start)
                samples+=1
                time.sleep(.025)
            print("PASS: overlay stable",samples,"samples, max UI ping",round(worst*1000),"ms",flush=True)
        desktop=w.RECT()
        assert u.SystemParametersInfoW(48,0,c.byref(desktop),0)
        assert bounds(panel,c.byref(rect)) and desktop.right-rect.right==24 and desktop.bottom-rect.bottom==24
        print("PASS: overlay bottom right with 24 px work area insets at 96 DPI",flush=True)
        stable_record(.75,repeat=True)
        for k in (32,18,17):
            key(k,0,2,0)
        print("PASS: held keys and repeated Space do not toggle the recording",flush=True)
        stable_record(3.4)
        click(610)
        wait("mouse stops hotkey recording",lambda:txt(ctrl(home,610))=="Диктовать",30)
        wait("finished status hides",lambda:not visible(panel),6)
        click(610)
        wait("mouse starts recording",lambda:visible(panel) and txt(ctrl(home,610))=="Завершить",3)
        stable_record(.5)
        key(27,0,0,0); key(27,0,2,0)
        wait("cancel with Escape",lambda:txt(ctrl(home,610))=="Диктовать")
        wait("cancel status hides",lambda:not visible(panel),6)
        def set_key(keys,label,action=0):
            focus(home)
            click(616)
            picker=wait("open shortcut picker",lambda:dialog("Клавиши диктовки"))
            focus(picker)
            if action:
                send(ctrl(picker,412),0x14e,action,0)
                send(picker,273,412+(1<<16),ctrl(picker,412))
            assert not any(ctrl(picker,i) for i in (407,409,411))
            assert not visible(ctrl(picker,1))
            for k in keys: key(k,0,0,0)
            try:
                wait("capture "+label,lambda:txt(ctrl(picker,406))==label,3)
                assert visible(picker)
            finally:
                for k in reversed(keys): key(k,0,2,0)
            wait("auto apply "+label,lambda:not visible(picker) and (action or txt(ctrl(home,616))==label))
        set_key((17,16),"Ctrl + Shift")
        chord(17,67)
        assert not visible(panel)
        for keys,label in [((119,),"F8"),((17,32),"Ctrl + Space")]:
            set_key(keys,label)
            chord(*keys)
            wait("start with "+label,lambda:visible(panel) and txt(ctrl(home,610))=="Завершить",3)
            stable_record(.5)
            chord(27)
            wait("cancel "+label,lambda:not visible(panel),6)
            if label=="F8": set_key(keys,label)
        set_key((17,18,32),"Ctrl + Alt + Space")
        if not whisper:
            assert "F9" in txt(ctrl(home,620))
            set_key((121,),"F10",2)
            set_key((118,),"F7",3)
            set_key((117,),"F6",4)
        print("Memory dashboard working set and peak MiB",process_stats(client),flush=True)
        post(home,16,0,0)
        wait("close to tray",lambda:not visible(home))
        print("Memory tray and peak MiB",process_stats(client),flush=True)
        calls.clear()
        if whisper:
            with wave.open("human.wav","rb") as f:
                assert (f.getframerate(),f.getsampwidth(),f.getnchannels())==(16000,2,1)
                human_pcm=f.readframes(f.getnframes())
            assert 8*32000 < len(human_pcm) < 15*32000
            Path("speech.pcm").write_bytes(human_pcm)
        target=subprocess.Popen([str(Path("desktop-test.exe").resolve()),"editor"])
        try:
            field=wait("target editor",lambda:find("Edit",None))
            focus(field)
            time.sleep(.15)
            shortcut()
            wait("real shortcut shows recording overlay",lambda:visible(panel),3)
            assert txt(ctrl(home,610))=="Завершить"
            wait("preview request",lambda:calls and calls[0][0]=="preview.wav",15 if human_pcm else 5)
            time.sleep(len(human_pcm)/32000 if human_pcm else 2.1)
            assert visible(panel)
            assert foreground()==field
            assert bounds(panel,c.byref(rect))
            at(rect.right-95,rect.top+26)
            assert foreground()==field,"overlay stole keyboard focus"
            wait("final ASR response",lambda:any(n=="recording.wav" for n,_ in calls),35)
            result=next(t for n,t in calls if n=="recording.wav")
            wait("final text pasted at cursor",lambda:txt(field)==result)
            if human_pcm:
                assert any(n=="preview.wav" and t.strip() for n,t in calls)
                print("PASS: human utterance recognized and pasted in separate editor",flush=True)
            wait("history result",lambda:send(ctrl(home,614),0x18b,0,0)>0)
            log=(Path(os.environ["LOCALAPPDATA"])/"BloodASR"/"dictation.log").read_text("ascii")
            assert "asr.http=200" in log and "delivery=1" in log and "test-whisper" not in log, log
            assert log.count("cue=1")==1 and log.count("cue=2")==1,log
            print("PASS: one start and one stop cue despite repeated ASR updates",flush=True)
            print("PASS: tray, overlay stop, retained focus, real paste and diagnostic stages",flush=True)
            if not whisper:
                def start_hold():
                    key(120,0,0,0)
                    wait("hold F9",lambda:txt(ctrl(home,610))=="Завершить")
                def stop_hold():
                    key(120,0,2,0)
                def point(offset):
                    assert bounds(panel,c.byref(rect))
                    at(rect.right-offset,rect.top+26)
                scenario.extend(["fail","recovered","slow","queued"])
                start_hold()
                point(207)
                wait("collapse",lambda:bounds(panel,c.byref(rect)) and rect.bottom-rect.top==54)
                point(207)
                wait("expand",lambda:bounds(panel,c.byref(rect)) and rect.bottom-rect.top==162)
                point(165)
                time.sleep(.55)
                point(165)
                time.sleep(.3)
                stop_hold()
                wait("failed ASR returns to idle",lambda:len(recordings)==1 and txt(ctrl(home,610))=="Диктовать")
                point(110)
                wait("retry without another recording",lambda:len(recordings)==2 and txt(ctrl(home,610))=="Диктовать")
                assert recordings[0]==recordings[1]
                time.sleep(.12)
                chord(118)
                wait("repeat paste shortcut",lambda:txt(field).endswith("recovered"))
                start_hold()
                time.sleep(.35)
                stop_hold()
                wait("slow job started",lambda:len(recordings)==3)
                chord(121)
                wait("second recording while first pending",lambda:txt(ctrl(home,610))=="Завершить")
                time.sleep(.45)
                chord(121)
                wait("two ordered results",lambda:txt(field).endswith("slowqueued"))
                assert len(recordings)==4 and not scenario
                print("PASS: PTT, second key, pause, compact panel, HTTP 503, same audio, repeated paste, ordered queue",flush=True)
                expected=txt(field)
                for i in range(100):
                    token=f"[{i:03d}]"
                    scenario.append(token)
                    key(120,0,0,0)
                    time.sleep(.26)
                    key(120,0,2,0)
                    expected+=token
                    deadline=time.monotonic()+4
                    while txt(field)!=expected and time.monotonic()<deadline: time.sleep(.02)
                    assert txt(field)==expected,(i,ascii(txt(field)[-50:]),ascii(txt(ctrl(home,610))),len(scenario))
                print("PASS: 100 consecutive PTT recordings through HTTP to the editor",process_stats(client),flush=True)
                post(panel,0x8000+21,5,0)
                dlg=wait("open LLM settings",lambda:dialog("BloodASR    /    Настройки"))
                send(ctrl(dlg,306),241,1,0)
                post(ctrl(dlg,1),245,0,0)
                wait("enable LLM",lambda:not visible(dlg))
                focus(field)
                wait("focus external editor",lambda:foreground()==field)
                time.sleep(.15)
                scenario.append("проверим результат")
                start_hold()
                time.sleep(.4)
                stop_hold()
                diag=Path(os.environ["LOCALAPPDATA"])/"BloodASR"/"dictation.log"
                wait("LLM processing remains visible",lambda:visible(panel) and "asr.http=200" in diag.read_text("ascii"))
                assert foreground()==field
                wait("Russian correction received and inserted",lambda:txt(field).endswith("Проверим результат."))
                assert "llm.http=200" in diag.read_text("ascii")
                sample=c.create_unicode_buffer("outside initial selection outside")
                send(field,12,0,c.addressof(sample))
                send(field,0xb1,8,25)
                assert send(field,0xb0,0,0)==(25<<16)+8
                scenario.append("uppercase")
                chord(117)
                wait("voice edit starts with selected text",lambda:txt(ctrl(home,610))=="Завершить")
                time.sleep(.42)
                chord(117)
                wait("voice edit replaces selection",lambda:txt(field)=="outside INITIAL SELECTION outside")
                post(panel,0x8000+21,5,0)
                dlg=wait("file settings",lambda:dialog("BloodASR    /    Настройки"))
                send(ctrl(dlg,306),241,0,0)
                post(ctrl(dlg,1),245,0,0)
                wait("disable corrections",lambda:not visible(dlg))
                # This popup editor may otherwise still cover the toolbar after restoring from the tray.
                post(field,16,0,0)
                wait("close external editor",lambda:not visible(field))
                post(panel,0x8000+21,13,0)
                wait("restore dashboard",lambda:visible(home))
                focus(home)
                wait("bring toolbar to front",lambda:foreground()==home)
                assert api("IsWindowEnabled",w.BOOL,w.HWND)(ctrl(home,617))
                click(617)
                prefs=wait("file options",lambda:dialog("Словарь и стиль"))
                send(ctrl(prefs,805),0x14e,2,0)
                send(ctrl(prefs,806),0x14e,2,0)
                post(ctrl(prefs,1),245,0,0)
                wait("three workers, SubRip",lambda:not visible(prefs))
                pcm=(Path("speech.pcm").read_bytes()*30)[:32000*30]
                with wave.open("fixture.wav","wb") as file:
                    file.setframerate(16000)
                    file.setsampwidth(2)
                    file.setnchannels(1)
                    file.writeframes(pcm)
                file_run=True
                click(611)
                progress=wait("open WAV",lambda:dialog("BloodASR    /    Расшифровка файла"))
                wait("complete file",lambda:txt(ctrl(progress,2))=="Закрыть",20)
                output=Path("test.srt").read_text(encoding="utf-8")
                assert len(file_parts)>=3 and b"".join(file_parts)==pcm,(len(file_parts),ascii(txt(ctrl(progress,503))))
                assert output.startswith("1\n00:00:00,000 --> ") and "00:00:30,000" in output,output
                assert [line for line in output.splitlines() if line.startswith("Part")]==[f"Part {i+1}" for i in range(len(file_parts))]
                print("PASS: WAV decoding, 3 concurrent POSTs, exact audio coverage, ordered SRT",flush=True)
                def close_progress(h):
                    post(ctrl(h,2),245,0,0)
                    wait("dismiss file dialog",lambda:not visible(h))
                close_progress(progress)
                post(ctrl(home,617),245,0,0)
                prefs=wait("reopen file options",lambda:dialog("Словарь и стиль"))
                send(ctrl(prefs,806),0x14e,0,0)
                post(ctrl(prefs,1),245,0,0)
                wait("serial requests",lambda:not visible(prefs))
                file_run="interrupt"
                post(ctrl(home,611),245,0,0)
                progress=wait("new WAV job",lambda:dialog("BloodASR    /    Расшифровка файла"))
                error=wait("simulated failure on second part",lambda:dialog("BloodASR"))
                assert len(checkpoint_parts)==1 and ctrl(error,2)
                post(ctrl(error,2),245,0,0)
                wait("cancel retry and keep part 1",lambda:txt(ctrl(progress,2))=="Закрыть")
                close_progress(progress)
                partial=Path("partial.srt").read_text(encoding="utf-8")
                assert partial.count(" --> ")==1 and "Part 1" in partial,partial
                file_run="resume"
                post(ctrl(home,611),245,0,0)
                question=wait("offer to resume unchanged source",lambda:dialog("BloodASR"))
                assert ctrl(question,6)
                post(ctrl(question,6),245,0,0)
                progress=wait("resume WAV",lambda:dialog("BloodASR    /    Расшифровка файла"))
                wait("complete resumed file",lambda:txt(ctrl(progress,2))=="Закрыть",20)
                rest=Path("resume.srt").read_text(encoding="utf-8")
                assert len(checkpoint_parts)==len(file_parts) and b"".join(checkpoint_parts)==pcm
                assert rest.splitlines()[1].split(" --> ")[0]==partial.splitlines()[1].split(" --> ")[1]
                assert "Part 1" not in rest and "Part 2" in rest and "00:00:30,000" in rest
                print("PASS: interrupt, reopen after HTTP 503, resume exact PCM and SRT timeline",flush=True)
                close_progress(progress)
                file_run="multi"
                for i,name in enumerate(["one.wav","two.wav"],1):
                    with wave.open(name,"wb") as file:
                        file.setframerate(16000)
                        file.setsampwidth(2)
                        file.setnchannels(1)
                        file.writeframes(bytes([i])*64000)
                post(ctrl(home,611),245,0,0)
                question=wait("confirm sending two selected files",lambda:dialog("BloodASR"))
                assert ctrl(question,6)
                post(ctrl(question,6),245,0,0)
                progress=wait("second job in batch",lambda:dialog("BloodASR    /    Файл 2 из 2"))
                wait("batch complete",lambda:txt(ctrl(progress,2))=="Закрыть")
                assert "First" in Path("one.wav.srt").read_text(encoding="utf-8")
                assert "Second" in Path("two.wav.srt").read_text(encoding="utf-8")
                print("PASS: two selected WAVs, separate ordered output files",flush=True)
                close_progress(progress)
                file_run=False
                def privacy(on):
                    post(panel,0x8000+21,31,0)
                    d=wait("privacy options",lambda:dialog("Диктовка и приватность"))
                    for id in (951,952):
                        send(ctrl(d,id),241,int(on),0)
                    post(ctrl(d,1),245,0,0)
                    wait("save privacy options",lambda:not visible(d))
                privacy(True)
                start_count=len(recordings)
                scenario.extend(["warm","restored"])
                time.sleep(.92)
                start_hold()
                time.sleep(.24)
                stop_hold()
                wait("warm audio submitted",lambda:len(recordings)==start_count+1 and txt(ctrl(home,610))=="Диктовать")
                clip=recordings[-1]
                assert 17600<=len(clip)<=35200 and Path("speech.pcm").read_bytes().find(clip)>0,len(clip)
                print("PASS: 400 ms pre-roll precedes hotkey speech, contiguous bytes",len(clip),flush=True)
                backups=Path(os.environ["LOCALAPPDATA"])/"BloodASR"/"Recovery"
                assert not list(backups.glob("*.voice"))
                time.sleep(.45)
                start_hold()
                wait("pending encrypted snapshot",lambda:list(backups.glob("*.voice")))
                client.kill()
                client.wait()
                stop_hold()
                assert len(list(backups.glob("*.voice")))==1
                client=subprocess.Popen([str(Path("dictation-test.exe").resolve())])
                home=wait("restart after crash",lambda:find("BloodASRHome",None))
                panel=find("OWLiteWindow","BloodASR")
                time.sleep(.45)
                assert len(recordings)==start_count+1
                post(panel,0x8000+21,35,0)
                question=wait("confirm recovery",lambda:dialog("BloodASR"))
                assert ctrl(question,6)
                post(ctrl(question,6),245,0,0)
                wait("restore after restart and remove file",lambda:len(recordings)==start_count+2 and not list(backups.glob("*.voice")))
                assert len(recordings[-1])>=64000 and Path("speech.pcm").read_bytes().find(recordings[-1])>=0
                privacy(False)
                print("PASS: forced process termination, restart, explicit recovery, original PCM and cleanup",flush=True)
                import array
                # A 48 kHz stereo float playback device plus the timed WinMM fixture.
                counts=(len(recordings),len(calls))
                post(panel,0x8000+21,32,0)
                meeting=wait("record meeting dialog",lambda:dialog("BloodASR    /    Запись встречи"))
                wait("meeting reached one second",lambda:"00:00:01" in txt(ctrl(meeting,970)))
                post(ctrl(meeting,1),245,0,0)
                question=wait("confirm sending saved meeting",lambda:dialog("BloodASR"))
                post(ctrl(question,7),245,0,0)
                wait("decline meeting upload",lambda:not visible(question))
                with wave.open("meeting-test.wav","rb") as f:
                    assert f.getframerate()==16000 and f.getsampwidth()==2 and f.getnchannels()==1
                    assert f.getnframes()>=16000
                    mix=array.array("h",f.readframes(16000))
                raw=array.array("h",Path("speech.pcm").read_bytes()[:32000])
                expected=[min(32767,max(-32768,int(3*(x+8192)/4))) for x in raw]
                assert mix.tolist()==expected and (len(recordings),len(calls))==counts
                print("PASS: saved mixed WAV, first 16000 samples exact, declined upload",flush=True)
                # Verify the keyboard insertion path against a real Chromium renderer.
                browsers=[Path(os.environ[root])/app for root in ("ProgramFiles","ProgramFiles(x86)")
                          for app in ("Google/Chrome/Application/chrome.exe","Microsoft/Edge/Application/msedge.exe")]
                exe=next(p for p in browsers if p.is_file())
                page=Path("paste.html").resolve()
                page.write_text("""<!doctype html><meta charset="utf-8"><title>BloodASR-browser</title>
                  <textarea autofocus style="position:fixed;inset:0;width:100%;height:100%"
                  oninput="document.title='BloodASR-result-'+this.value"></textarea>""",encoding="utf-8")
                browser=subprocess.Popen([str(exe),"--no-first-run","--no-default-browser-check",
                    "--disable-background-networking","--disable-sync","--window-size=700,420",
                    "--user-data-dir="+str(Path("paste-profile").resolve()),"--app="+page.as_uri()])
                enum_cb=c.WINFUNCTYPE(w.BOOL,w.HWND,w.LPARAM)
                enum_windows=api("EnumWindows",w.BOOL,enum_cb,w.LPARAM)
                title=api("GetWindowTextW",c.c_int,w.HWND,w.LPWSTR,c.c_int)
                def caption(h):
                    buf=c.create_unicode_buffer(512)
                    title(h,buf,len(buf))
                    return buf.value
                def find_browser():
                    matches=[]
                    @enum_cb
                    def each(h,p):
                        if visible(h) and "BloodASR-browser" in caption(h): matches.append(h)
                        return True
                    enum_windows(each,0)
                    return matches[0] if matches else None
                web=None
                try:
                    web=wait("Chromium textarea loaded",find_browser,25)
                    time.sleep(.65)
                    focus(web)
                    assert bounds(web,c.byref(rect))
                    at((rect.left+rect.right)//2,(rect.top+rect.bottom)//2)
                    wait("Chromium has focus",lambda:foreground()==web)
                    scenario.append("Проверка браузера")
                    start_hold()
                    time.sleep(.48)
                    assert visible(panel) and foreground()==web
                    stop_hold()
                    wait("Chromium pasted Unicode into textarea through Ctrl+V",
                         lambda:"BloodASR-result-Проверка браузера" in caption(web))
                finally:
                    if web: post(web,16,0,0)
                    try: browser.wait(4)
                    except subprocess.TimeoutExpired: browser.terminate()
                # Dedicated dashboard binding, early modifier release and muted feedback.
                post(panel,0x8000+21,13,0)
                wait("dashboard after browser",lambda:visible(home))
                post(ctrl(home,620),245,0,0)
                picker=wait("dashboard PTT picker",lambda:dialog("Клавиши диктовки"))
                assert send(ctrl(picker,412),0x147,0,0)==1
                focus(picker)
                time.sleep(.15)
                key(17,0,0,0)
                key(119,0,0,0)
                wait("capture Ctrl + F8",lambda:txt(ctrl(picker,406))=="Ctrl + F8")
                key(119,0,2,0)
                time.sleep(.1)
                assert visible(picker),"saved before last release"
                key(17,0,2,0)
                wait("bind Ctrl + F8",lambda:"Ctrl + F8" in txt(ctrl(home,620)))
                post(ctrl(home,612),245,0,0)
                dlg=wait("sound settings",lambda:dialog("BloodASR    /    Настройки"))
                post(ctrl(dlg,402),245,0,0)
                enabled=api("IsWindowEnabled",w.BOOL,w.HWND)
                wait("quiet disables preview and cues",lambda:not enabled(ctrl(dlg,426)) and not enabled(ctrl(dlg,206)))
                post(ctrl(dlg,427),245,0,0)
                wait("reset shows panel and restores controls",lambda:enabled(ctrl(dlg,426)) and enabled(ctrl(dlg,206)))
                send(ctrl(dlg,426),241,0,0)
                post(ctrl(dlg,1),245,0,0)
                wait("mute feedback",lambda:not visible(dlg))
                scenario.append("modifier")
                key(17,0,0,0)
                key(119,0,0,0)
                try:
                    wait("chord PTT active",lambda:visible(panel) and txt(ctrl(home,610))=="Завершить")
                    time.sleep(.49)
                    key(17,0,2,0)
                    wait("release Ctrl before F8 stops dictation",lambda:not scenario and txt(ctrl(home,610))=="Диктовать")
                    assert "cue=" not in diag.read_text("ascii")
                    print("PASS: PTT on dashboard, early modifier release and mute",flush=True)
                finally:
                    key(119,0,2,0)
                    key(17,0,2,0)
                # No preset, secondary click or Apply. Each gesture uses normal Windows key events.
                def check_hold(keys,label,reverse=True):
                    set_key(keys,label,1)
                    assert label in txt(ctrl(home,620))
                    scenario.append("multi")
                    order=list(reversed(keys)) if reverse else list(keys)
                    try:
                        for k in order[:-1]: key(k,0,0,0)
                        time.sleep(.16)
                        assert txt(ctrl(home,610))=="Диктовать","subset triggered dictation"
                        key(order[-1],0,0,0)
                        wait("start "+label,lambda:visible(panel) and txt(ctrl(home,610))=="Завершить")
                        for _ in range(5): key(order[-1],0,0,0)
                        time.sleep(.46)
                        assert txt(ctrl(home,610))=="Завершить"
                        key(order[0],0,2,0)
                        wait("finish on first release "+label,lambda:txt(ctrl(home,610))=="Диктовать")
                    finally:
                        for k in order: key(k,0,2,0)
                    wait("exactly one upload "+label,lambda:not scenario)
                check_hold((17,16),"Ctrl + Shift")
                check_hold((17,18),"Ctrl + Alt")
                check_hold((ord("A"),ord("S")),"A + S")
                check_hold(tuple(range(65,75))," + ".join("ABCDEFGHIJ"))
                check_hold((16,),"Левый Shift")
                post(ctrl(home,620),245,0,0)
                picker=wait("check duplicate between actions",lambda:dialog("Клавиши диктовки"))
                focus(picker)
                time.sleep(.15)
                chord(121)
                wait("duplicate offers explicit transfer",lambda:visible(ctrl(picker,1)))
                chord(27)
                wait("Escape keeps old binding",lambda:not visible(picker) and "Левый Shift" in txt(ctrl(home,620)))
                set_key((120,),"F9",1)

                # No model downloads. The second model exists ONLY in this fixture.
                server_calls=len(calls)
                def services():
                    post(ctrl(home,612),245,0,0)
                    d=wait("ASR settings",lambda:dialog("BloodASR    /    Настройки"))
                    post(ctrl(d,431),245,0,0)
                    wait("engine selector",lambda:visible(ctrl(d,641)))
                    return d
                def choose(d,id,index):
                    assert send(ctrl(d,id),0x14e,index,0)==index
                    send(d,0x111,id|0x10000,ctrl(d,id))
                dlg=services()
                prior_url=txt(ctrl(dlg,201))
                prior_name=txt(ctrl(dlg,202))
                assert prior_url and prior_name
                choose(dlg,641,1)
                assert visible(ctrl(dlg,652)) and not visible(ctrl(dlg,201))
                assert not send(ctrl(dlg,306),240,0,0)
                data=Path(os.environ["LOCALAPPDATA"])/"BloodASR"/"Models"/"fixture"/"test.bin"
                data.parent.mkdir(parents=True,exist_ok=True)
                data.write_bytes(bytes(3244))
                choose(dlg,652,1)
                choose(dlg,654,1)
                post(ctrl(dlg,210),245,0,0)
                wait("bad local checksum rejected",lambda:"сумма" in txt(ctrl(dlg,410)))
                data.unlink()
                choose(dlg,652,1)
                choose(dlg,654,1)
                post(ctrl(dlg,656),245,0,0)
                wait("package worker installs a 3244-byte test WAV, no weights",
                     lambda:"Готово" in txt(ctrl(dlg,410)),45)
                assert data.read_bytes()[:4]==b"RIFF"
                post(ctrl(dlg,210),245,0,0)
                wait("local fixture opens",lambda:"открыл" in txt(ctrl(dlg,410)))
                post(ctrl(dlg,1),245,0,0)
                wait("save local ASR",lambda:not visible(dlg))
                focus(home)
                time.sleep(.25)
                key(120,0,0,0)
                try:
                    wait("local PTT",lambda:visible(panel) and txt(ctrl(home,610))=="Завершить")
                    wait("offline preview without HTTP",lambda:"preview.local=200" in diag.read_text("ascii"))
                finally:
                    key(120,0,2,0)
                wait("offline final without HTTP",lambda:"asr.local=200" in diag.read_text("ascii"))
                wait("local delivery complete",lambda:txt(ctrl(home,610))=="Диктовать")
                post(ctrl(home,611),245,0,0)
                progress=wait("offline WAV",lambda:dialog("BloodASR    /    Расшифровка файла"))
                wait("offline subtitles",lambda:txt(ctrl(progress,2))=="Закрыть",20)
                offline=Path("offline.srt").read_text(encoding="utf-8")
                assert "Проверка локального режима." in offline and "00:00:30,000" in offline,offline
                close_progress(progress)
                assert len(calls)==server_calls
                dlg=services()
                assert visible(ctrl(dlg,652)) and send(ctrl(dlg,654),0x147,0,0)==1
                # Upgrade the already installed fixed language pack. Only a
                # second test WAV should load. No model or detector weights.
                added=data.with_name("test-lid.bin")
                saved_stamp=data.stat().st_mtime_ns
                for index, words in [(2,"Запусти Docker Compose."),(3,"Вторая фраза. Next sentence.")]:
                    choose(dlg,654,index)
                    if index==2:
                        assert "TinyLID" in txt(ctrl(dlg,656)) and not added.exists()
                        post(ctrl(dlg,1),245,0,0)
                        wait("missing optional detector blocks save",lambda:"Сначала" in txt(ctrl(dlg,410)))
                        assert not added.exists()
                        post(ctrl(dlg,656),245,0,0)
                        wait("add detector fixture without replacing base files",
                             lambda:"Готово" in txt(ctrl(dlg,410)),45)
                        assert added.read_bytes()==data.read_bytes() and data.stat().st_mtime_ns==saved_stamp
                    assert "Удалить" in txt(ctrl(dlg,656))
                    post(ctrl(dlg,1),245,0,0)
                    wait("save language mode",lambda:not visible(dlg))
                    Path("offline.srt").unlink()
                    post(ctrl(home,611),245,0,0)
                    progress=wait("bilingual file",lambda:dialog("BloodASR    /    Расшифровка файла"))
                    wait("local bilingual subtitles",lambda:txt(ctrl(progress,2))=="Закрыть",20)
                    assert words in Path("offline.srt").read_text(encoding="utf-8")
                    close_progress(progress)
                    assert len(calls)==server_calls
                    dlg=services()
                    assert send(ctrl(dlg,654),0x147,0,0)==index
                    print("PASS: persisted local mode, correct channel and no HTTP",index)
                added.unlink()
                choose(dlg,654,1)
                assert "Удалить" in txt(ctrl(dlg,656))
                choose(dlg,641,0)
                assert (txt(ctrl(dlg,201)),txt(ctrl(dlg,202)))==(prior_url,prior_name)
                post(ctrl(dlg,1),245,0,0)
                wait("restore prior server",lambda:not visible(dlg))
                data.unlink()
                print("PASS: mock engine, real Windows PTT, preview, offline final, original server restored")
        finally:
            if target.poll() is None: target.terminate()
            target.wait()
    finally:
        client.terminate()
        client.wait()
        http.shutdown()

# Run the shipping executable with no hardware dependency. The stored device
# name intentionally does not exist on this disposable Windows host.
if not whisper:
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER,r"Software\BloodASR",0,winreg.KEY_SET_VALUE) as k:
        winreg.SetValueEx(k,"InputDevice",0,winreg.REG_SZ,"BloodASR-absent-fixture")
        try:
            home=None
            client=subprocess.Popen([str(Path("../bundle/BloodASR.exe").resolve()),"--background"])
            try:
                profile=Path(os.environ["LOCALAPPDATA"])/"BloodASR"
                wait("real EXE starts in tray",lambda:"background" in (profile/"startup.log").read_text())
                panel=find("OWLiteWindow","BloodASR")
                assert panel and not visible(panel) and not find("BloodASRHome",None)
                time.sleep(.5)
                print("Memory shipping EXE background before audio, working set and peak MiB",process_stats(client),flush=True)
                shortcut()
                wait("missing microphone shows error over other windows",
                     lambda:visible(panel) and "mic.winmm=2" in (profile/"dictation.log").read_text())
                time.sleep(.5)
                assert visible(panel)
                area=w.RECT()
                client_bounds=api("GetClientRect",w.BOOL,w.HWND,c.POINTER(w.RECT))
                assert client_bounds(panel,c.byref(area))
                point=(area.bottom//6)<<16 | (area.right*44//100)
                send(panel,0x201,1,point)
                send(panel,0x202,0,point)
                prefs=wait("panel opens microphone chooser",lambda:dialog("BloodASR    /    Настройки"))
                assert visible(ctrl(prefs,420)) and visible(ctrl(prefs,428)) and not visible(panel)
                assert "Отключён" in txt(ctrl(prefs,420)),txt(ctrl(prefs,420))
                assert send(ctrl(prefs,420),0x14e,0,0)==0
                send(prefs,6,1,0)  # Return to the app from Windows settings.
                assert send(ctrl(prefs,420),0x147,0,0)==0
                print("PASS: packaged EXE, background hotkey, disconnected microphone and input selection",flush=True)
            finally:
                client.terminate()
                client.wait()
        finally:
            winreg.DeleteValue(k,"InputDevice")
