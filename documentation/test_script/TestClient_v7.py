#! python3
import socket, random, sys, json, time, select
#import multiprocessing as mp
#import asyncio
import multiprocessing as mp

import numpy

import matplotlib.pyplot as plt

import tkinter as tk
from tkinter import scrolledtext, simpledialog
import queue

from matplotlib.figure import Figure
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg

import msvcrt
import threading

import struct
import ctypes
from ctypes import wintypes

""" ====================================================================================================
GLOBALS
==================================================================================================== """
# HOST = '192.168.1.130' # Change the ip address here to the server computer.
HOST = 'localhost'
json_port = 1234
data_port = 1235
live_port = 1236

NUM_FRAMES = 0
RUNNING = True
GET_IMAGES = False
SHOW_IMAGES = True

live_frame_rate = 0
live_index = 0

LISTEN_PLOT_DATA = None
LISTEN_PLOT_LOCK = threading.Lock()

GET_PLOT_DATA = None
GET_PLOT_LOCK = threading.Lock()

num_pic = 0
sum_of_all = 0
LIVE_CHUNK_SIZE = 6000000
PRINT_HEARTBEAT = False
PRINT_LIVE_FRAME_INFO = False

UI_ROOT = None
UI_LOG_QUEUE = queue.Queue()

UI_GET_FIG = None
UI_GET_AX = None
UI_GET_IM = None
UI_GET_CANVAS = None

UI_LISTEN_FIG = None
UI_LISTEN_AX = None
UI_LISTEN_IM = None
UI_LISTEN_CANVAS = None

APP_EXIT = False

CLIENT_STATE_LOCK = threading.Lock()
CLIENT_STATE = {
    "connected": False,
    "connecting": False,
    "acq_active": False,
    "listen_enabled": False,
    "json_socket": None,
    "data_socket": None,
    "live_socket": None,
    "lock": None,
    "status_q": None,
    "data_thr_q": None,
    "live_thr_q": None,
    "data_recv_thr": None,
    "live_data_thr": None,
}

def GET_ALL():
    return '{{"cmd":"GET","id":{},"values":"*"}}'.format(random.randrange(100))
def START(): 
    return '{{"cmd":"ACTION","id":{},"values":"START"}}'.format(random.randrange(100))
def STOP(): 
    return '{{"cmd":"ACTION","id":{},"values":"STOP"}}'.format(random.randrange(100))
def DATA(index=0):
    return '{{"cmd":"DATA","id":{},"index":{}}}'.format(random.randrange(100), index)
def SET(par, val):
    return '{{"cmd":"SET","id":{},"values":{{"{}":"{}"}}}}'.format(random.randrange(100),par,val)
def GET(par):
    return '{{"cmd":"GET","id":{},"values":"{}"}}'.format(random.randrange(100), par)
def DET_OFF():
    return '{{"cmd":"ACTION","id":{},"values":"DET_OFF"}}'.format(random.randrange(100))
def MON_ON():
    return '{{"cmd":"ACTION","id":{},"values":"MONITOR_ON"}}'.format(random.randrange(100))
def MON_OFF():
    return '{{"cmd":"ACTION","id":{},"values":"MONITOR_OFF"}}'.format(random.randrange(100))
def REPLACE_ADD(on=True):
    return f'{{"cmd":"SET","id":{random.randrange(100)},"values":{{"replaceAdd":"{on}"}}}}'
def GET_IMAGE():
    return '{{"cmd":"ACTION","id:{},"values":"GET_IMAGE"}}'.format(random.randrange(100))
def GET_ACQ_STATS():
    return '{{"cmd":"ACTION","id:{},"values":"GET_ACQ_STATS"}}'.format(random.randrange(100))


class ServerDisconnected(Exception):
    pass

def configure_socket(sock, timeout_s=3):
    sock.settimeout(timeout_s)

    # Enable TCP keepalive
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)

    # Windows-specific keepalive timing:
    # after 5 s idle, start probing every 1 s
    try:
        sock.ioctl(socket.SIO_KEEPALIVE_VALS, (1, 5000, 1000))
    except (AttributeError, OSError):
        pass

    return sock

'''
UI_HELPER----------------------------------
'''

class TextRedirector:
    def __init__(self, q):
        self.q = q

    def write(self, text):
        if text:
            self.q.put(text)

    def flush(self):
        pass

def set_connection_state(**kwargs):
    with CLIENT_STATE_LOCK:
        CLIENT_STATE.update(kwargs)

def get_connection_state():
    with CLIENT_STATE_LOCK:
        return dict(CLIENT_STATE)

def cleanup_connection():
    state = get_connection_state()

    data_recv_thr = state["data_recv_thr"]
    live_data_thr = state["live_data_thr"]
    data_thr_q = state["data_thr_q"]
    live_thr_q = state["live_thr_q"]
    json_socket = state["json_socket"]
    data_socket = state["data_socket"]
    live_socket = state["live_socket"]

    if data_recv_thr is not None and data_recv_thr.is_alive():
        try:
            data_thr_q.put("EXIT")
        except:
            pass
        data_recv_thr.join(timeout=1)

    if live_data_thr is not None and live_data_thr.is_alive():
        try:
            live_thr_q.put("EXIT")
        except:
            pass
        live_data_thr.join(timeout=1)

    for s in (json_socket, data_socket, live_socket):
        if s is not None:
            try:
                s.close()
            except:
                pass

    set_connection_state(
        connected=False,
        connecting=False,
        acq_active=False,
        listen_enabled=False,
        json_socket=None,
        data_socket=None,
        live_socket=None,
        lock=None,
        status_q=None,
        data_thr_q=None,
        live_thr_q=None,
        data_recv_thr=None,
        live_data_thr=None,
    )

def start_connection_workers(json_socket, data_socket, live_socket):
    lock = mp.Lock()
    status_q = mp.Queue()

    data_thr_q = mp.Queue()
    data_recv_thr = threading.Thread(
        target=recv_data,
        args=(json_socket, data_socket, data_thr_q, status_q, lock),
        daemon=True
    )
    data_recv_thr.start()

    live_thr_q = mp.Queue()
    live_data_thr = threading.Thread(
        target=live_data,
        args=(json_socket, live_socket, live_thr_q, status_q, lock),
        daemon=True
    )
    live_data_thr.start()

    set_connection_state(
        connected=True,
        connecting=False,
        acq_active=False,
        listen_enabled=True,
        json_socket=json_socket,
        data_socket=data_socket,
        live_socket=live_socket,
        lock=lock,
        status_q=status_q,
        data_thr_q=data_thr_q,
        live_thr_q=live_thr_q,
        data_recv_thr=data_recv_thr,
        live_data_thr=live_data_thr,
    )

    live_thr_q.put("ACQ_ACTIVE")
    print("LISTEN auto-started")

def connection_manager():
    while not APP_EXIT:
        state = get_connection_state()

        if state["connected"] or state["connecting"]:
            time.sleep(0.2)
            continue

        set_connection_state(connecting=True)
        try:
            print(f"Trying to connect to {HOST}...")
            json_socket, data_socket, live_socket = connect_to_server()
            start_connection_workers(json_socket, data_socket, live_socket)
            print("UI connection state: CONNECTED")
        except Exception as exc:
            print(f"Connection manager error: {exc}")
            set_connection_state(connecting=False, connected=False)
            time.sleep(2)

'''
Connect to the server over the JSON/command and data sockets
'''
def connect_to_server():
    json_socket = None
    data_socket = None
    live_socket = None
    try:
        print("Making cmd socket...")
        json_socket = configure_socket(socket.socket(socket.AF_INET, socket.SOCK_STREAM), 3)
        print(f"Connecting to port {json_port}...")
        json_socket.connect((HOST, json_port))

        print("Making data socket...")
        data_socket = configure_socket(socket.socket(socket.AF_INET, socket.SOCK_STREAM), 3)
        print(f"Connecting to port {data_port}...")
        data_socket.connect((HOST, data_port))

        print("Making live socket...")
        live_socket = configure_socket(socket.socket(socket.AF_INET, socket.SOCK_STREAM), 3)
        print(f"Connecting to port {live_port}...")
        live_socket.connect((HOST, live_port))

        print("Connected.")
        print(f"json_socket={json_socket.getsockname()}")
        print(f"data_socket={data_socket.getsockname()}")
        print(f"live_socket={live_socket.getsockname()}")

        return (json_socket, data_socket, live_socket)

    except (ConnectionRefusedError, TimeoutError, OSError) as exc:
        for s in (json_socket, data_socket, live_socket):
            if s is not None:
                try:
                    s.close()
                except:
                    pass
        raise exc

def check_socket_alive_passive(sock, name="socket"):
    
    # Passive check: only detects disconnect if the OS already knows about it (uses windows automatic 10s probe)
    
    try:
        readable, _, errored = select.select([sock], [], [sock], 0)

        if errored:
            raise ServerDisconnected(f"{name} error state")

        if readable:
            try:
                data = sock.recv(1, socket.MSG_PEEK)
            except BlockingIOError:
                return True
            except (ConnectionResetError, OSError) as exc:
                raise ServerDisconnected(f"{name} failed passive check: {exc}")

            if data == b'':
                raise ServerDisconnected(f"{name} closed by peer")

        return True

    except (ValueError, OSError) as exc:
        raise ServerDisconnected(f"{name} invalid or closed: {exc}")
    
def disconnect_from_server(json_socket, data_socket, live_socket):
    json_socket.close()
    data_socket.close()
    live_socket.close()
    
'''
Send a message to the server and if the reply has 'index' object,
store it in the global data_index 
'''

def push_listen_plot_to_ui(plot):
    global LISTEN_PLOT_DATA, LISTEN_PLOT_LOCK
    with LISTEN_PLOT_LOCK:
        LISTEN_PLOT_DATA = plot.copy()

def push_get_plot_to_ui(plot):
    global GET_PLOT_DATA, GET_PLOT_LOCK
    with GET_PLOT_LOCK:
        GET_PLOT_DATA = plot.copy()

def update_get_plot():
    global UI_GET_AX, UI_GET_IM, UI_GET_CANVAS
    global GET_PLOT_DATA, GET_PLOT_LOCK

    if not SHOW_IMAGES:
        return

    plot = None
    with GET_PLOT_LOCK:
        if GET_PLOT_DATA is not None:
            plot = GET_PLOT_DATA
            GET_PLOT_DATA = None

    if plot is None:
        return

    if UI_GET_AX is None or UI_GET_CANVAS is None:
        return

    if UI_GET_IM is None:
        UI_GET_IM = UI_GET_AX.imshow(plot, cmap='hot', interpolation='nearest')
        UI_GET_AX.set_title("GET_IMAGE")
    else:
        UI_GET_IM.set_data(plot)
        UI_GET_IM.set_clim(vmin=plot.min(), vmax=plot.max())

    UI_GET_CANVAS.draw_idle()

def update_listen_plot():
    global UI_LISTEN_AX, UI_LISTEN_IM, UI_LISTEN_CANVAS
    global LISTEN_PLOT_DATA, LISTEN_PLOT_LOCK

    if not SHOW_IMAGES:
        return

    plot = None
    with LISTEN_PLOT_LOCK:
        if LISTEN_PLOT_DATA is not None:
            plot = LISTEN_PLOT_DATA
            LISTEN_PLOT_DATA = None

    if plot is None:
        return

    if UI_LISTEN_AX is None or UI_LISTEN_CANVAS is None:
        return

    if UI_LISTEN_IM is None:
        UI_LISTEN_IM = UI_LISTEN_AX.imshow(plot, cmap='hot', interpolation='nearest')
        UI_LISTEN_AX.set_title("LISTEN")
    else:
        UI_LISTEN_IM.set_data(plot)
        UI_LISTEN_IM.set_clim(vmin=plot.min(), vmax=plot.max())

    UI_LISTEN_CANVAS.draw_idle()

def get_string(json_socket):
    
    string = ''
    start_time = time.time()
    char_ret = False
    while True:
        try:
            data = json_socket.recv(1)
        except (ConnectionResetError, OSError) as exc:
            raise ServerDisconnected(f"JSON recv failed: {exc}")
        if data == b'':
            raise ServerDisconnected("JSON socket closed by server")                    
        if data == b'\r': 
            char_ret = True
        elif data == b'\n' and char_ret:
            break
        elif time.time() - start_time > 5:
            raise ServerDisconnected("JSON reply timeout")
        else:
            char_ret = False
            string += data.decode("utf-8")
    print(string)
    
    return string
    
def send_msg(cmd, json_socket, lock, receive=True, debug=False):
    start_time = time.time()
    
    if debug:
        print("Sending message: {}".format(cmd))
    time_start = time.time()
    msg = cmd + '\r\n'
    msg = msg.encode()
    with lock:
        try:
            json_socket.sendall(msg)
        except (BrokenPipeError, ConnectionResetError, OSError) as exc:
            raise ServerDisconnected(f"JSON send failed: {exc}")
        string = ""
        if receive:
            char_ret = False
            while True:
                try:
                    data = json_socket.recv(1)
                except (ConnectionResetError, OSError) as exc:
                    raise ServerDisconnected(f"JSON recv failed: {exc}")
                if data == b'':
                    raise ServerDisconnected("JSON socket closed by server")                    
                if data == b'\r': 
                    char_ret = True
                elif data == b'\n' and char_ret:
                    break
                elif time.time() - start_time > 5:
                    raise ServerDisconnected("JSON reply timeout")
                else:
                    char_ret = False
                    string += data.decode("utf-8")
                #print(data)
            
            try:
                #print("Parsing JSON...")
                string = string.replace('\\','/')
                json_out = json.loads(string)
                
                if 'values' in json_out:
                    for value in json_out['values']:
                        if debug:
                            print(value)
                elif debug:
                    print(f"Reply: '{string}'")
            except:
                print("Error parsing json: ",sys.exc_info()[0])
                print(f"{string}")
            if debug:
                print(">>> Reply:\n{}".format(string))
                print("Time taken: {}".format(time.time() - time_start))
            
            return string

def recv_exact(sock, nbytes, chunk_size=65536):
    data = bytearray()
    while len(data) < nbytes:
        remaining = nbytes - len(data)
        want = min(chunk_size, remaining)

        try:
            chunk = sock.recv(want)

        except BlockingIOError:
            time.sleep(0.001)
            continue

        except socket.timeout:
            print(f"recv_exact_debug: TIMEOUT after {len(data)} / {nbytes} bytes")
            raise

        if chunk == b'':
            raise RuntimeError(f"Socket closed after {len(data)} / {nbytes} bytes")

        data.extend(chunk)
        #print(f"recv_exact_debug: got {len(chunk)} bytes, total {len(data)} / {nbytes}")

    return bytes(data)

def get_live_img(sock):
    #start_time = time.time()
    
    global num_pic, sum_of_all
    global LIVE_PLOT_DATA, LIVE_PLOT_LOCK
    
    # If there is no data waiting at all, just return
    readable, _, _ = select.select([sock], [], [], 0)
    if not readable:
        return False

    header = recv_exact(sock, 20)
    #print([hex(x) for x in header[0:20]])

    marker = int.from_bytes(header[0:4], byteorder='big', signed=False)

    if marker != 0xF0F0:
        print(f"Live header did not start with marker: {hex(marker)}")
        return False

    width = int.from_bytes(header[8:12], byteorder='big', signed=False)
    height = int.from_bytes(header[12:16], byteorder='big', signed=False)
    length = int.from_bytes(header[16:20], byteorder='big', signed=False)

    # heartbeat: marker present, but no data
    if length == 0:
        if PRINT_HEARTBEAT:
            print("length = 0 ==================================================")
        return False

    if PRINT_LIVE_FRAME_INFO:
        print(f"Live frame: {width}x{height}, length={length}")

    data = recv_exact(sock, length)

    arr_one = numpy.frombuffer(data, dtype='<u4')
    sum_one = arr_one.sum()
    
    num_pic += 1
    sum_of_all += sum_one

    if PRINT_LIVE_FRAME_INFO:
        print(f"Live frame #{num_pic}, sum={sum_one}")

    if SHOW_IMAGES:
        plot = arr_one.reshape((height, width))
        push_listen_plot_to_ui(plot)
            
    #delta_time = time.time() - start_time
    #print(f'Time it took: {delta_time}')
    return True    
        
def get_image(data_socket):
    try:
        header = data_socket.recv(40)
        #print(">>> Data header:")
        #print([hex(x) for x in header[0:40]])
        
        marker = int.from_bytes(header[0:4], byteorder='big', signed=False)
        
        if hex(marker) == '0xf0f0':
            #print("marker found")
            
            index = int.from_bytes(header[4:8], byteorder='big', signed=True)
            state = int.from_bytes(header[8:12], byteorder='big', signed=False)
            acq_scans = int.from_bytes(header[12:16], byteorder='big', signed=False)
            width = int.from_bytes(header[16:20], byteorder='big', signed=False)
            height = int.from_bytes(header[20:24], byteorder='big', signed=False)
            length = int.from_bytes(header[24:28], byteorder='big', signed=False)
            cur_width = int.from_bytes(header[28:32], byteorder='big', signed=False)
            cur_height = int.from_bytes(header[32:36], byteorder='big', signed=False)
            cur_length = int.from_bytes(header[36:40], byteorder='big', signed=False)
            print(f"    index:  {index}")
            print(f"    state:  {state}")
            print(f"    length: {length} num pixels: {height*width}")
            if length:
                try:
                    data_one = data_socket.recv(length)
                    while len(data_one) < length:
                        data_one += data_socket.recv(length - len(data_one))
                    
                    arr_one = numpy.frombuffer(data_one, dtype='<u4')
                    sum_one = arr_one.sum()
                    print(f"sum of first data channel: {sum_one}")
                    
                    if SHOW_IMAGES:
                        plot = arr_one.reshape((height, width))
                        push_get_plot_to_ui(plot)
                    
                    data_two = data_socket.recv(cur_length)
                    while len(data_two) < cur_length:
                        data_two += data_socket.recv(cur_length - len(data_two))
                        
                    arr_two = numpy.frombuffer(data_two, dtype='<u4')   # little endian, unsigned 32 bit
                    sum_two = arr_two.sum()
                    print(f"sum of 2nd data channel: {sum_two}")
                    
                    if SHOW_IMAGES:
                        plot = arr_two.reshape((cur_height, cur_width))
                        push_get_plot_to_ui(plot)
                        
                    return index
                except Exception as exc:
                    print(f"Caught exception {exc} reading the rest of the data")
                    raise
        else:
            print(f"ERROR: marker={marker}/{hex(marker)}")
            raise RuntimeError("Failed reading data header start word")
    except (BlockingIOError, TimeoutError) as err:
        #print("blocking err")
        return -1
    
""" ====================================================================================================
TASKS
==================================================================================================== """

# read_console is obsolete, was used in input_task.
    
def read_console(buffer):
    while msvcrt.kbhit():
        ch = msvcrt.getwche()

        if ch == '\r':
            print()
            line = ''.join(buffer)
            buffer.clear()
            return line

        elif ch == '\x08':  # backspace
            if buffer:
                buffer.pop()
                sys.stdout.write(' \b')
                sys.stdout.flush()
        else:
            buffer.append(ch)

    return None
    
# input_task is obsolete, run_command is the new equivalent function. Kept for reference.

def input_task(json_socket, data_socket, live_socket, data_queue, live_queue, status_queue, lock):
    global num_pic, sum_of_all
    print(">>>>>>> Client started")
    acq_active = False
    prompt_shown = False
    last_passive_check = 0
    passive_check_interval = 0.5  # seconds
    input_buffer = []

    while True:
        update_live_plot()
        
        if not prompt_shown:
            print("Enter command:")
            prompt_shown = True

        # Check if worker reported disconnect
        while not status_queue.empty():
            msg = status_queue.get_nowait()
            if msg == "DISCONNECTED":
                raise ServerDisconnected("Worker reported lost connection")
            elif msg == "EXIT":
                return

        # Passive connection check while idle
        now = time.time()
        if now - last_passive_check > passive_check_interval:
            check_socket_alive_passive(json_socket, "json socket")
            check_socket_alive_passive(data_socket, "data socket")
            check_socket_alive_passive(live_socket, "live socket") #---------------------------------------------
            last_passive_check = now

        # Nonblocking keyboard input
        s = read_console(input_buffer)
        if s is None:
            update_live_plot()
            time.sleep(0.05)
            continue

        s = s.strip()

        if s == '':
            prompt_shown = False
            continue

        elif s == 'EXIT':
            data_queue.put("EXIT")
            live_queue.put("EXIT")
            status_queue.put("EXIT")
            return

        elif s == 'START':
            send_msg(START(), json_socket, lock)
            time.sleep(0.5) #Should not be here for debugging
            '''
            if not acq_active:
                acq_active = True #SHould be True, testing right now
                data_queue.put("ACQ_ACTIVE")
                live_queue.put("ACQ_ACTIVE")
                time.sleep(0.1)
                '''
        elif s == 'LISTEN':
            num_pic = 0
            sum_of_all = 0
            if not acq_active:
                acq_active = True
                #data_queue.put("ACQ_ACTIVE")
                live_queue.put("ACQ_ACTIVE")
                time.sleep(0.1)

        elif s == 'STOP':
            if acq_active:
                acq_active = False
                data_queue.put("ACQ_ACTIVE")
                live_queue.put("ACQ_ACTIVE")
                time.sleep(0.5)

            send_msg(STOP(), json_socket, lock)
            print("STOP msg sent")

        elif s == 'SET_DET_ZERO':
            send_msg(SET('startX',0), json_socket, lock)
            send_msg(SET('startY',0), json_socket, lock)
            send_msg(SET('endX',0), json_socket, lock)
            send_msg(SET('endY',0), json_socket, lock)
            send_msg(SET('numSlices',0), json_socket, lock)

        elif s == 'SET_DET_MAX':
            send_msg(SET('startX',0), json_socket, lock)
            send_msg(SET('endX',657), json_socket, lock)
            send_msg(SET('startY',0), json_socket, lock)
            send_msg(SET('endY',491), json_socket, lock)

        elif s == 'SET':
            print('<parameter>=<value>: ')
            prompt_shown = False
            continue

        elif s == 'GET_ALL':
            send_msg(GET_ALL(), json_socket, lock)

        elif s == 'GET':
            print('<parameter>:')
            prompt_shown = False
            continue

        elif s == 'help' or s == 'h':
            print("Test client for MBSEA project. Sends commands over socket to MBSEA server. "
                  "Available commands: GET_ALL, SET, START, STOP, DATA; EXIT to stop")

        elif s == 'DET_OFF':
            send_msg(DET_OFF(), json_socket, lock)

        elif s == 'MON_ON':
            send_msg(MON_ON(), json_socket, lock)

        elif s == 'MON_OFF':
            send_msg(MON_OFF(), json_socket, lock)

        elif s == 'REPLACE_ADD':
            send_msg(REPLACE_ADD(), json_socket, lock)

        elif s == 'GET_IMAGE':
            send_msg(GET_IMAGE(), json_socket, lock)
            get_image(data_socket)

        elif s == 'ACQ_STATS':
            send_msg(GET_ACQ_STATS(), json_socket, lock)
            print(f"Frame index: {get_image(data_socket)}")

        else:
            print(f"ERR: invalid command '{s}'")

        prompt_shown = False
            
def run_command(cmd):
    global num_pic, sum_of_all, APP_EXIT

    cmd = cmd.strip().upper()
    state = get_connection_state()

    if cmd == 'EXIT':
        APP_EXIT = True
        cleanup_connection()
        if UI_ROOT is not None:
            UI_ROOT.after(0, UI_ROOT.destroy)
        return

    if not state["connected"]:
        print(f"Cannot run '{cmd}': not connected.")
        return

    json_socket = state["json_socket"]
    data_socket = state["data_socket"]
    live_queue = state["live_thr_q"]
    data_queue = state["data_thr_q"]
    lock = state["lock"]

    try:
        if cmd == 'START':
            reply = send_msg(START(), json_socket, lock)
            print(f"START sent REPLY: {reply}")

        elif cmd == 'STOP':
            if state["acq_active"]:
                set_connection_state(acq_active=False)
                data_queue.put("ACQ_ACTIVE")

            send_msg(STOP(), json_socket, lock)
            print("STOP sent")

        elif cmd == 'LISTEN':
            num_pic = 0
            sum_of_all = 0

            if state["listen_enabled"]:
                set_connection_state(listen_enabled=False, acq_active=False)
                live_queue.put("ACQ_ACTIVE")
                print("LISTEN stopped")
                time.sleep(0.1)
            else:
                set_connection_state(listen_enabled=True, acq_active=True)
                live_queue.put("ACQ_ACTIVE")
                print("LISTEN started")
                time.sleep(0.1)

        elif cmd == 'GET_IMAGE':
            send_msg(GET_IMAGE(), json_socket, lock)
            get_image(data_socket)
            print("GET_IMAGE sent")

        elif cmd == 'GET_ALL':
            strt_time = time.time()
            reply = send_msg(GET_ALL(), json_socket, lock)
            end_time = time.time()
            delta_time = end_time - strt_time
            print("GET_ALL sent")
            count = reply.count('"name"')
            print(f'REPLY: {reply}\nAMOUNT: {count}\nTime it took: {round(delta_time, 4)}s')

        elif cmd == 'SET_DET_ZERO':
            send_msg(SET('startX', 0), json_socket, lock)
            send_msg(SET('startY', 0), json_socket, lock)
            send_msg(SET('endX', 0), json_socket, lock)
            send_msg(SET('endY', 0), json_socket, lock)
            send_msg(SET('numSlices', 0), json_socket, lock)
            print("SET_DET_ZERO sent")

        elif cmd == 'SET_DET_MAX':
            send_msg(SET('startX', 0), json_socket, lock)
            send_msg(SET('endX', 657), json_socket, lock)
            send_msg(SET('startY', 0), json_socket, lock)
            send_msg(SET('endY', 491), json_socket, lock)
            print("SET_DET_MAX sent")

        elif cmd == 'DET_OFF':
            send_msg(DET_OFF(), json_socket, lock)
            print("DET_OFF sent")

        elif cmd == 'MON_ON':
            send_msg(MON_ON(), json_socket, lock)
            print("MON_ON sent")

        elif cmd == 'MON_OFF':
            send_msg(MON_OFF(), json_socket, lock)
            print("MON_OFF sent")

        elif cmd == 'REPLACE_ADD':
            send_msg(REPLACE_ADD(), json_socket, lock)
            print("REPLACE_ADD sent")

        elif cmd == 'ACQ_STATS':
            send_msg(GET_ACQ_STATS(), json_socket, lock)
            print(f"Frame index: {get_image(data_socket)}")

        elif cmd == 'GET':
            par = simpledialog.askstring("GET", "Parameter name:", parent=UI_ROOT)
            if par:
                send_msg(GET(par), json_socket, lock)
                print(f"GET sent for '{par}'")
                
        elif cmd == 'GET_DEFLX':
            par = 'deflX'
            reply = send_msg(GET(par), json_socket, lock)
            #val = get_string(json_socket)
            print("GET_deflX sent")
            #print(f'REPLY: {reply}\nDATA: {val}')
            print(f'REPLY: {reply}')            
            
        elif cmd == 'SET_DEFLX':
            par = 'deflX'
            val = '1'
            send_msg(SET(par, val), json_socket, lock)
            print(f"SET sent: {par}={val}")
            
        elif cmd == 'SET':
            par = simpledialog.askstring("SET", "Parameter name:", parent=UI_ROOT)
            if not par:
                return
            val = simpledialog.askstring("SET", f"Value for '{par}':", parent=UI_ROOT)
            if val is None:
                return
            send_msg(SET(par, val), json_socket, lock)
            print(f"SET sent: {par}={val}")

        elif cmd == 'HELP':
            print("Test client for MBSEA project. Sends commands over socket to MBSEA server. "
                  "Available commands: GET_ALL, SET, GET, START, STOP, DET_OFF, MON_ON, MON_OFF, "
                  "REPLACE_ADD, GET_IMAGE, ACQ_STATS, LISTEN, EXIT")

        else:
            print(f"ERR: invalid command '{cmd}'")

    except ServerDisconnected as exc:
        print(f"Lost connection while running '{cmd}': {exc}")
        cleanup_connection()
    
#async def recv_data(socket):
    
def recv_data(json_socket, data_socket, queue, status_queue, lock):
    '''
    Receive data over the data socket, test that the length is correct (hint: it's not)
    and print (what should be) the message header
    '''
    num_frames = 0
    acq_active = False
    last_index = -1
    start_time = 0
    while True:
        #time.sleep(1)
        if not queue.empty():
            msg = queue.get_nowait()
            print(f"Data recv thread got msg: {msg}")
            if "EXIT" in msg:
                return
            elif "ACQ_ACTIVE" in msg:
                if acq_active:
                    acq_time = time.time() - start_time
                    print("="*80)
                    print("   Data acquisition stats:")
                    print(f"   num_frames={num_frames}\n   time={acq_time}\n   =>{num_frames/acq_time} frames/s")
                    print("="*80)
                    print("\n")
                else:
                    print("Start acquisition...")
                    start_time = time.time()
                acq_active = not acq_active
                num_frames = 0
            
        if acq_active:
            send_msg(GET_IMAGE(), json_socket, lock, debug=False)
            try:
                index = get_image(data_socket)
            except Exception as err:
                print(f"Caught exception {err}. Last good index = {last_index}")
                status_queue.put("DISCONNECTED")
                return
            if index != -1 and index != last_index:
                last_index = index
                num_frames = num_frames + 1
                
            
            #await asyncio.sleep(0)
            
    print(f"Finished listening for data. Num frames received = {num_frames}")
         
# Changed data_socket to live_socket in input

def live_data(json_socket, live_socket, queue, status_queue, lock):
    '''
    Receive data over the data socket, test that the length is correct (hint: it's not)
    and print (what should be) the message header
    '''
    num_frames = 0
    acq_active = False
    last_index = -1
    start_time = 0
    while True:
        #time.sleep(1)
        if not queue.empty():
            msg = queue.get_nowait()
            if "EXIT" in msg:
                return
            elif "ACQ_ACTIVE" in msg:
                if acq_active:
                    acq_time = time.time() - start_time
                    print("="*80)
                    print("   LIVE acquisition stats:")
                    print(f"   num_frames={num_frames}\n   time={acq_time}\n   =>{num_frames/acq_time} frames/s")
                    print("="*80)
                    print("\n")
                else:
                    #print("Start acquisition...")
                    start_time = time.time()
                acq_active = not acq_active
                num_frames = 0
        
        if acq_active:
            try:
                if get_live_img(live_socket):
                    num_frames += 1
        
            except (BlockingIOError, socket.timeout):
                # nothing available right now on live socket
                pass
        
            except Exception as err:
                print(f"Caught exception {err}. Last good index = {last_index}")
                status_queue.put("DISCONNECTED")
                return
        
        '''
        if acq_active:
            try:
                if get_live_img(live_socket):
                    num_frames += 1
                    # Changed data_socket ot live socket
                
                
            except Exception as err:
                print(f"Caught exception {err}. Last good index = {last_index}")
                status_queue.put("DISCONNECTED")
                return
         '''       
            
            #await asyncio.sleep(0)
            
    print(f"Finished listening for data. Num frames received = {num_frames}")

def run_tk_ui():
    global UI_ROOT
    global UI_GET_FIG, UI_GET_AX, UI_GET_IM, UI_GET_CANVAS
    global UI_LISTEN_FIG, UI_LISTEN_AX, UI_LISTEN_IM, UI_LISTEN_CANVAS
    global APP_EXIT
    
    colour = "#808080"
    plot_bkgrnd = "#949494"
    
    APP_EXIT = False

    root = tk.Tk()
    root.configure(bg=colour)
    UI_ROOT = root
    root.title("MBSEA Client")
    root.geometry("1600x850")

    # Main layout
    main_frame = tk.Frame(root, bg=colour)
    main_frame.pack(fill="both", expand=True)

    control_frame = tk.Frame(main_frame, width=340, bg=colour)
    control_frame.pack(side="left", fill="y", padx=10, pady=10)

    content_frame = tk.Frame(main_frame, bg=colour)
    content_frame.pack(side="right", fill="both", expand=True, padx=10, pady=10)

    plots_frame = tk.Frame(content_frame, bg=colour)
    plots_frame.pack(side="top", fill="both", expand=True)

    terminal_frame = tk.Frame(root, height=220, bg=colour)
    terminal_frame.pack(side="bottom", fill="x", padx=10, pady=(0, 10))

    status_var = tk.StringVar(value="Disconnected")
    listen_button_var = tk.StringVar(value="LISTEN STOP")
    
    status_box = tk.Label(
        control_frame,
        textvariable=status_var,
        anchor="center",
        width=16,
        height=2,
        relief="solid",
        bd=1,
        font=("TkDefaultFont", 10, "bold"),
        bg="red",
        fg="white"
    )
    status_box.pack(fill="x", pady=(0, 12))

    # button columns
    button_columns_frame = tk.Frame(control_frame, bg=colour)
    button_columns_frame.pack(fill="both", expand=False)

    button_col_left = tk.Frame(button_columns_frame, bg=colour)
    button_col_left.pack(side="left", fill="y", padx=(0, 8))

    button_col_right = tk.Frame(button_columns_frame, bg=colour)
    button_col_right.pack(side="left", fill="y", padx=(8, 0))

    buttons = {}

    left_buttons = [
        ("START", "START"),
        ("STOP", "STOP"),
        ("GET_IMAGE", "GET_IMAGE"),
        ("LISTEN", "LISTEN_VAR"),
        ("GET_ALL", "GET_ALL"),
        ("GET", "GET"),
        ("SET", "SET"),
        ("EXIT", "EXIT"),
        ("GET_deflX", "GET_deflX")
    ]

    right_buttons = [
        ("SET_DET_ZERO", "SET_DET_ZERO"),
        ("SET_DET_MAX", "SET_DET_MAX"),
        ("DET_OFF", "DET_OFF"),
        ("MON_ON", "MON_ON"),
        ("MON_OFF", "MON_OFF"),
        ("REPLACE_ADD", "REPLACE_ADD"),
        ("ACQ_STATS", "ACQ_STATS"),
        ("HELP", "HELP"),
        ("SET_deflX", "SET_deflX")
    ]

    for text, command_name in left_buttons:
        if command_name == "LISTEN_VAR":
            btn = tk.Button(
                button_col_left,
                textvariable=listen_button_var,
                width=16,
                height=2,
                font=("TkDefaultFont", 10, "bold"),
                command=lambda: run_command("LISTEN")
            )
            buttons["LISTEN"] = btn
        else:
            btn = tk.Button(
                button_col_left,
                text=text,
                width=16,
                height=2,
                font=("TkDefaultFont", 10, "bold"),
                command=lambda n=command_name: run_command(n)
            )
            buttons[command_name] = btn
        btn.pack(pady=4)

    for text, command_name in right_buttons:
        btn = tk.Button(
            button_col_right,
            text=text,
            width=16,
            height=2,
            font=("TkDefaultFont", 10, "bold"),
            command=lambda n=command_name: run_command(n)
        )
        buttons[command_name] = btn
        btn.pack(pady=4)

    plots_frame.grid_rowconfigure(0, weight=1)
    plots_frame.grid_columnconfigure(0, weight=3)
    plots_frame.grid_columnconfigure(1, weight=1)

    get_plot_frame = tk.Frame(plots_frame, bd=2, relief="groove", bg="#2b2b2b")
    get_plot_frame.grid(row=0, column=0, sticky="nsew", padx=(0, 5))

    listen_plot_frame = tk.Frame(plots_frame, bd=2, relief="groove", bg="#2b2b2b")
    listen_plot_frame.grid(row=0, column=1, sticky="nsew", padx=(5, 0))

    # GET_IMAGE plot
    UI_GET_FIG = Figure(figsize=(7, 5), dpi=100, facecolor=plot_bkgrnd)
    UI_GET_AX = UI_GET_FIG.add_subplot(111)
    UI_GET_AX.set_title("GET_IMAGE")
    UI_GET_CANVAS = FigureCanvasTkAgg(UI_GET_FIG, master=get_plot_frame)
    UI_GET_CANVAS.get_tk_widget().pack(fill="both", expand=True)
    UI_GET_IM = None

    # LISTEN plot
    UI_LISTEN_FIG = Figure(figsize=(3, 5), dpi=100, facecolor=plot_bkgrnd)
    UI_LISTEN_AX = UI_LISTEN_FIG.add_subplot(111)
    UI_LISTEN_AX.set_title("LISTEN")
    UI_LISTEN_CANVAS = FigureCanvasTkAgg(UI_LISTEN_FIG, master=listen_plot_frame)
    UI_LISTEN_CANVAS.get_tk_widget().pack(fill="both", expand=True)
    UI_LISTEN_IM = None

    # Terminal
    terminal = scrolledtext.ScrolledText(terminal_frame, wrap="word", height=12, bg='black', fg="white", insertbackground="white")
    terminal.pack(fill="both", expand=True)

    # Redirect stdout/stderr
    original_stdout = sys.stdout
    original_stderr = sys.stderr
    sys.stdout = TextRedirector(UI_LOG_QUEUE)
    sys.stderr = TextRedirector(UI_LOG_QUEUE)

    def set_button_states():
        state = get_connection_state()
        connected = state["connected"]

        for name, btn in buttons.items():
            if name == "EXIT":
                btn.config(state="normal")
            else:
                btn.config(state="normal" if connected else "disabled")

        if connected:
            status_var.set("Connected")
            status_box.config(bg="green", fg="white")
        elif state["connecting"]:
            status_var.set("Connecting...")
            status_box.config(bg="yellow", fg="black")
        else:
            status_var.set("Disconnected")
            status_box.config(bg="red", fg="white")

        if state["listen_enabled"]:
            listen_button_var.set("LISTEN STOP")
        else:
            listen_button_var.set("LISTEN START")

    def pump_terminal():
        while True:
            try:
                msg = UI_LOG_QUEUE.get_nowait()
            except queue.Empty:
                break
            else:
                terminal.insert("end", msg)
                terminal.see("end")
        root.after(50, pump_terminal)

    def pump_plots():
        update_get_plot()
        update_listen_plot()
        root.after(50, pump_plots)

    def passive_check():
        state = get_connection_state()
        if state["connected"]:
            try:
                check_socket_alive_passive(state["json_socket"], "json socket")
                check_socket_alive_passive(state["data_socket"], "data socket")
                check_socket_alive_passive(state["live_socket"], "live socket")
            except ServerDisconnected as exc:
                print(f"Passive check detected disconnect: {exc}")
                cleanup_connection()
        root.after(500, passive_check)

    def check_status():
        state = get_connection_state()
        status_q = state["status_q"]

        if status_q is not None:
            try:
                while not status_q.empty():
                    msg = status_q.get_nowait()
                    if msg == "DISCONNECTED":
                        print("Worker reported lost connection")
                        cleanup_connection()
                    elif msg == "EXIT":
                        cleanup_connection()
            except Exception as exc:
                print(f"Status polling error: {exc}")

        set_button_states()

        if not APP_EXIT:
            root.after(100, check_status)

    def on_close():
        run_command("EXIT")

    root.protocol("WM_DELETE_WINDOW", on_close)

    threading.Thread(target=connection_manager, daemon=True).start()

    set_button_states()
    pump_terminal()
    pump_plots()
    passive_check()
    check_status()

    try:
        root.mainloop()
    finally:
        APP_EXIT = True
        cleanup_connection()
        sys.stdout = original_stdout
        sys.stderr = original_stderr

def main():
    try:
        run_tk_ui()
    except KeyboardInterrupt:
        print("Exiting.")
    finally:
        cleanup_connection()   
       
if __name__ == "__main__":
	main()
