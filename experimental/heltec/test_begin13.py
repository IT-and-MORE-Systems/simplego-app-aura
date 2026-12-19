from io import BytesIO, StringIO
from begin13 import startup

class Wire(BytesIO):
    timeout=2
    writes=0
    size=8
    def write(self, data):
        assert data==b"AURA13!\n"
        self.writes+=1
        return self.size

ready=b"READY13\n"
ack=ready+b"D13 ack AURA13 8 100 7000\n"
step=ack+b"D13 in esp_wifi_init 0 101 6900\n"
ok=step+b"D13 out esp_wifi_init 0 102 6800\nD13 out aura_start 0 103 6700\nBEGIN13\n"
for stream, size, expected in [
    (ok,8,None),
    (ready,7,"Short command"),
    (ready+b"BEGIN13\n",8,"Invalid startup"),
    (step,8,"timeout after in esp_wifi_init"),
    (step+b"D13 out esp_wifi_init 257 104 6000\nREFUSED\n",8,"esp_wifi_init 257"),
    (step+b"rst:0xc\nD13 boot esp_reset_reason 4 120 6000\n",8,"esp_reset_reason 4"),
    (ready+b"D13 reject uart_read_bytes 5 110 6700\n",8,"reject"),
    (step+b"BEG",8,"partial=b'BEG'")]:
    p=Wire(stream)
    p.size=size
    log=StringIO()
    try:
        startup(p,log,.02)
        assert not expected
    except (RuntimeError,TimeoutError):
        assert expected and expected in log.getvalue(),log.getvalue()
    assert p.writes==1 and p.timeout==2
print("8 startup protocol cases passed")
