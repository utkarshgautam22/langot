# Large-file LAN transfer (C, cross-platform)

Raw TCP file transfer with no HTTP/TLS overhead. The implementation is tuned for
large files with 8 MiB streaming buffers, 16 MiB socket windows, 64-bit file sizes,
and throttled progress output. Files larger than 2 GiB are supported, including
20 GiB, 50 GiB, and larger files.

## Build

**Windows (MinGW-w64):**
```
gcc -O2 -o server.exe server.c -lws2_32
gcc -O2 -o client.exe client.c -lws2_32
```
(MSVC works too — just link `ws2_32.lib`, no code changes needed.)

**Linux / macOS:**
```
gcc -O2 -pthread -o server server.c
gcc -O2 -pthread -o client client.c
```

## Usage

The server owns the source file. It listens on a TCP port and sends that same file
to every client that connects. Each client connection is handled by its own worker
thread, so multiple clients can download concurrently.

The intended flow is:
- `server` listens for a client connection
- when a client connects, `server` sends the file it was started with
- `client` connects to the server and saves the incoming file locally

### 1) Start the server (sender)
On the machine that owns the file:
```
server.exe "C:\path\to\bigfile.zip" 5001
```
Or on Linux/macOS:
```
./server "/path/to/bigfile.zip" 5001
```

This starts listening on port 5001 and waits for clients. Keep this process running
while clients connect. The file path must be quoted when it contains spaces.

The file path and port are server arguments:

```text
server[.exe] <source_file> [port]
```

The default port is `5001`. Running the server without a source file prints usage
information and exits.

### 2) Start the client (receiver)
On the receiving machine:
```
client.exe 192.168.1.42 5001 "C:\Downloads"
```
Or on Linux/macOS:
```
./client 192.168.1.42 5001 "$HOME/incoming"
```

The client connects, receives the file, and saves it in the specified output
directory using the original filename:

```text
client[.exe] <server_ip> [port] [output_directory]
```

The default port is `5001` and the default output directory is the current
directory. The client returns a nonzero exit code if the connection closes early
or the output file cannot be written.

### Exact Windows example

Sender machine:
```powershell
cd C:\Users\Utkarsh\Downloads\server
.\server.exe "C:\Users\Utkarsh\Downloads\Subnautica.Below.Zero.Build.03102025-OFME.part1.rar" 5001
```

Receiver machine:
```powershell
cd C:\Users\Utkarsh\Downloads\server
.\client.exe 192.168.1.42 5001 "C:\Users\Utkarsh\Downloads\server\incoming"
```

Use the same port on both commands. For example, a server on port `5001` will
not accept a client using port `50001`.

To download concurrently, start multiple client processes with different output
directories, or use the same output directory only when you intentionally want
the files to overwrite one another.

Find the server's LAN IP with `ipconfig` (Windows) or `ip addr` (Linux).

### Example output
Sender:
```
Listening on port 5001 for incoming clients...
Client connected from 192.168.1.42
Sending 'bigfile.zip' (1073741824 bytes)
Sending 'bigfile.zip' 52.1% (560.00/1024.00 MB) @ 95.32 MB/s ETA 00:00:09
Sent 'bigfile.zip' (1024.00 MB) in 10.75s (95.32 MB/s)
```

Receiver:
```
Connected to 192.168.1.42:5001, downloading file...
Receiving 'bigfile.zip' (1073741824 bytes)
Receiving 'bigfile.zip' 52.1% (560.00/1024.00 MB) @ 95.32 MB/s ETA 00:00:09
Received 'bigfile.zip' (1024.00 MB) in 10.75s (95.32 MB/s)
```

The saved file is written into the directory passed to the client, preserving the
original filename.

## Protocol

```
[4 bytes name_len][name_len bytes filename][8 bytes filesize][filesize bytes data]
```
All multi-byte integers are network byte order. The protocol has only a 12-byte
header per file and streams the payload without buffering the complete file in
memory.

## Tested

Verified with byte-identical loopback transfers, including a 5 GiB archive, and
with concurrent clients. A 5 GiB transfer reached approximately 936 MB/s on the
local test machine. Loopback speed is not representative of real WiFi/Ethernet
performance.

## Build notes

- Windows: `gcc -O2 -o server.exe server.c -lws2_32`
- Linux/macOS: `gcc -O2 -pthread -o server server.c`
- Client builds the same way, with `-pthread` on POSIX builds.

## Performance guidance

The program already uses large streaming buffers and concurrent worker threads.
For the fastest practical transfers:

1. Use a 5 GHz or 6 GHz Wi-Fi network when available; keep both devices near the access point.
2. Keep both source and destination on SSDs or NVMe drives.
3. Avoid running unrelated disk-heavy applications during a transfer.
4. Use one client per destination unless multiple independent transfers are needed.
5. Configure jumbo frames only when every network device and both computers support
   the same MTU.

Network speed is limited by the slowest part of the path: source disk, destination
disk, network adapter, cable, switch/router, or TCP congestion. The displayed
speed is measured at the application transfer layer.

## Limitations

- This is intended for trusted LANs. It does not provide encryption, authentication,
  access control, or resume-after-interruption.
- A failed transfer must currently be restarted from the beginning.
- Each active client uses its own worker thread and streaming buffer.
- The receiver writes to `<output_directory>/<original_filename>` and may overwrite
  an existing file with the same name.
