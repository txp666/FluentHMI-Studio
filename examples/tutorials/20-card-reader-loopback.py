#!/usr/bin/env python3
"""Run the card reader and HEX echo devices for FluentHMI tutorial 20."""

import argparse
import socketserver
import struct
import threading


HOST = "127.0.0.1"
UNIT = 1
ADDRESS = 16
WORDS = 2


class CardReader:
    def __init__(self, card_number, show_reads):
        self.card_number = card_number
        self.show_reads = show_reads
        self.lock = threading.Lock()

    def respond(self, unit, pdu):
        function = pdu[0]
        exception = function | 0x80
        if function not in (3, 16):
            return bytes((exception, 1))
        if len(pdu) < 5:
            return bytes((exception, 3))
        address, count = struct.unpack_from(">HH", pdu, 1)
        if (unit, address, count) != (UNIT, ADDRESS, WORDS):
            return bytes((exception, 2))

        with self.lock:
            if function == 3 and len(pdu) == 5:
                if self.show_reads:
                    print(f"FC03 read  {self.card_number} (0x{self.card_number:08X})", flush=True)
                return struct.pack(">BBI", function, 4, self.card_number)
            if function == 16 and len(pdu) == 10 and pdu[5] == 4:
                self.card_number = struct.unpack_from(">I", pdu, 6)[0]
                print(f"FC16 write {self.card_number} (0x{self.card_number:08X})", flush=True)
                return pdu[:5]
        return bytes((exception, 3))


class LoopbackServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


class ModbusHandler(socketserver.StreamRequestHandler):
    def handle(self):
        try:
            while header := self.rfile.read(7):
                if len(header) != 7:
                    return
                transaction, protocol, size, unit = struct.unpack(">HHHB", header)
                if protocol != 0 or not 2 <= size <= 254:
                    return
                pdu = self.rfile.read(size - 1)
                if len(pdu) != size - 1:
                    return
                response = self.server.reader.respond(unit, pdu)
                self.wfile.write(struct.pack(">HHHB", transaction, 0, len(response) + 1, unit) + response)
        except ConnectionError:
            return


class EchoHandler(socketserver.BaseRequestHandler):
    def handle(self):
        try:
            while chunk := self.request.recv(4096):
                line = f"RX {chunk.hex(' ').upper()}"
                print(line, flush=True)
                self.request.sendall(f"{line}\n".encode("ascii"))
        except ConnectionError:
            return


def port_number(text):
    port = int(text)
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError("port must be between 1 and 65535")
    return port


def card_number(text):
    try:
        number = int(text, 16 if text.lower().startswith("0x") else 10)
    except ValueError as error:
        raise argparse.ArgumentTypeError("card number must be decimal or 0x-prefixed hex") from error
    if not 0 <= number <= 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("card number must fit in an unsigned 32-bit integer")
    return number


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--modbus-port", type=port_number, default=46168, help="Modbus TCP port (default: 46168)")
    parser.add_argument("--raw-port", type=port_number, default=46170, help="HEX echo port (default: 46170)")
    parser.add_argument("--initial-card", type=card_number, default=0x12345678,
                        help="initial decimal or 0x-prefixed card number (default: 0x12345678)")
    parser.add_argument("--show-reads", action="store_true", help="print each FC03 read to show the polling cadence")
    args = parser.parse_args()
    if args.modbus_port == args.raw_port:
        parser.error("choose different ports for Modbus and HEX echo")

    try:
        with LoopbackServer((HOST, args.modbus_port), ModbusHandler) as modbus, \
             LoopbackServer((HOST, args.raw_port), EchoHandler) as echo:
            modbus.reader = CardReader(args.initial_card, args.show_reads)
            threading.Thread(target=echo.serve_forever, daemon=True).start()
            print(f"Modbus TCP {HOST}:{args.modbus_port} · HEX echo {HOST}:{args.raw_port}", flush=True)
            print(f"Initial card {args.initial_card} (0x{args.initial_card:08X}). Stop with Ctrl+C.", flush=True)
            try:
                modbus.serve_forever()
            except KeyboardInterrupt:
                print("Stopped", flush=True)
            finally:
                echo.shutdown()
    except OSError as error:
        parser.exit(1, f"Could not start loopback listeners: {error}\n")


if __name__ == "__main__":
    main()
