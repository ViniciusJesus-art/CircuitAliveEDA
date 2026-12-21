"""Optional external TCP terminal. Run manually after Play; standard Python only."""
import socket, threading
with socket.create_connection(("127.0.0.1",7778),timeout=60) as port:
    port.settimeout(None)
    def receive():
        try:
            while data:=port.recv(4096):
                print(data.decode("utf-8",errors="replace"),end="",flush=True)
        except OSError:pass
    threading.Thread(target=receive,daemon=True).start()
    print("TCP UART terminal; Ctrl-D/Ctrl-Z exits")
    try:
        while True:port.sendall((input()+"\r\n").encode())
    except (EOFError,KeyboardInterrupt,OSError):pass
