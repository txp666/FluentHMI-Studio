#!/usr/bin/env python3
"""Generate the minimal multi-architecture open62541 amalgamation into the CMake build tree.

Keeps the upstream third_party/open62541 Git submodule 100% unmodified while applying
patches/open62541-threadlocal-rng.patch to a separate build copy of src/ua_util.c.
"""

from __future__ import annotations

import hashlib
import shutil
import subprocess
import sys
from pathlib import Path

OPEN62541_VERSION = "v1.4.9"


def run_checked(cmd: list[str], cwd: Path) -> None:
    proc = subprocess.run(cmd, cwd=str(cwd), capture_output=True, text=True)
    if proc.returncode != 0:
        sys.stderr.write(f"Command failed ({proc.returncode}): {' '.join(cmd)}\n")
        if proc.stdout:
            sys.stderr.write(proc.stdout + "\n")
        if proc.stderr:
            sys.stderr.write(proc.stderr + "\n")
        sys.exit(proc.returncode)


def compute_stamp(src_root: Path, config_h: Path, patch_path: Path) -> str:
    h = hashlib.sha256()
    for p in (Path(__file__), config_h, patch_path, src_root / "src" / "ua_util.c"):
        h.update(p.read_bytes())
        h.update(b"\0")
    return h.hexdigest()


def main() -> int:
    if len(sys.argv) != 5:
        sys.stderr.write(
            "Usage: gen_open62541.py <open62541_src_dir> <out_gen_dir> <git_executable> <patch_path>\n"
        )
        return 2

    src_root = Path(sys.argv[1]).resolve()
    out_dir = Path(sys.argv[2]).resolve()
    git_exe = sys.argv[3]
    patch_path = Path(sys.argv[4]).resolve()

    gen_inc = out_dir / "src_generated" / "open62541"
    config_h = gen_inc / "config.h"
    if not config_h.is_file():
        sys.stderr.write(f"Missing configured open62541 config.h: {config_h}\n")
        return 1

    out_h = out_dir / "open62541.h"
    out_c = out_dir / "open62541.c"
    stamp_file = out_dir / ".stamp"
    expected_stamp = compute_stamp(src_root, config_h, patch_path)

    if out_h.is_file() and out_c.is_file() and stamp_file.is_file():
        if stamp_file.read_text(encoding="utf-8").strip() == expected_stamp:
            return 0

    # 1. Patch a separate build copy of src/ua_util.c so the submodule stays untouched.
    patched_root = out_dir / "patched"
    patched_ua_util = patched_root / "src" / "ua_util.c"
    patched_ua_util.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src_root / "src" / "ua_util.c", patched_ua_util)
    run_checked([git_exe, "apply", "--unsafe-paths", patch_path.as_posix()], cwd=patched_root)

    py = sys.executable

    # 2. Run open62541's pure-Python stdlib schema generators using POSIX forward-slash paths.
    #    (Upstream generate_datatypes.py and amalgamate.py split outfile on "/" to derive header guards.)
    run_checked(
        [
            py,
            "tools/generate_datatypes.py",
            "--type-bsd=tools/schema/Opc.Ua.Types.bsd",
            "--type-csv=tools/schema/NodeIds.csv",
            (gen_inc / "types").as_posix(),
        ],
        cwd=src_root,
    )
    run_checked(
        [
            py,
            "tools/generate_datatypes.py",
            "--selected-types=tools/schema/datatypes_transport.txt",
            "--type-bsd=tools/schema/Custom.Opc.Ua.Transport.bsd",
            "--import=TYPES#tools/schema/Opc.Ua.Types.bsd",
            "--type-csv=tools/schema/NodeIds.csv",
            "--no-builtin",
            "--internal",
            (gen_inc / "transport").as_posix(),
        ],
        cwd=src_root,
    )
    run_checked(
        [
            py,
            "tools/generate_nodeid_header.py",
            "tools/schema/NodeIds.csv",
            (gen_inc / "nodeids").as_posix(),
            "NS0",
        ],
        cwd=src_root,
    )
    run_checked(
        [
            py,
            "tools/generate_statuscode_descriptions.py",
            "tools/schema/StatusCode.csv",
            (gen_inc / "statuscodes").as_posix(),
        ],
        cwd=src_root,
    )

    # 3. Amalgamate open62541.h (exact order from upstream open62541 v1.4.9 CMakeLists.txt).
    header_inputs = [
        (gen_inc / "config.h").as_posix(),
        (gen_inc / "statuscodes.h").as_posix(),
        (gen_inc / "nodeids.h").as_posix(),
        "include/open62541/common.h",
        "include/open62541/types.h",
        (gen_inc / "types_generated.h").as_posix(),
        (gen_inc / "types_generated_handling.h").as_posix(),
        "include/open62541/util.h",
        "include/open62541/plugin/log.h",
        "include/open62541/plugin/accesscontrol.h",
        "include/open62541/plugin/pki.h",
        "include/open62541/plugin/securitypolicy.h",
        "include/open62541/plugin/eventloop.h",
        "include/open62541/plugin/nodestore.h",
        "include/open62541/plugin/historydatabase.h",
        "include/open62541/server_pubsub.h",
        "include/open62541/client.h",
        "include/open62541/server.h",
        "include/open62541/client_highlevel.h",
        "include/open62541/client_subscriptions.h",
        "include/open62541/client_highlevel_async.h",
        "plugins/include/open62541/plugin/accesscontrol_default.h",
        "plugins/include/open62541/plugin/pki_default.h",
        "plugins/include/open62541/plugin/log_stdout.h",
        "plugins/include/open62541/plugin/nodestore_default.h",
        "plugins/include/open62541/server_config_default.h",
        "plugins/include/open62541/client_config_default.h",
        "plugins/include/open62541/plugin/securitypolicy_default.h",
        "plugins/include/open62541/server_config_file_based.h",
        "plugins/include/open62541/plugin/log_syslog.h",
        "plugins/include/open62541/plugin/create_certificate.h",
    ]
    run_checked([py, "tools/amalgamate.py", OPEN62541_VERSION, out_h.as_posix(), *header_inputs], cwd=src_root)

    # 4. Amalgamate open62541.c (exact order from upstream open62541 v1.4.9 CMakeLists.txt,
    #    substituting our patched build copy of src/ua_util.c).
    source_inputs = [
        # lib_headers
        "arch/win32/ua_architecture.h",
        "arch/posix/ua_architecture.h",
        "deps/open62541_queue.h",
        "deps/pcg_basic.h",
        "deps/libc_time.h",
        "deps/base64.h",
        "deps/dtoa.h",
        "deps/mp_printf.h",
        "deps/itoa.h",
        "deps/ziptree.h",
        "src/ua_types_encoding_binary.h",
        "src/ua_util_internal.h",
        (gen_inc / "transport_generated.h").as_posix(),
        (gen_inc / "transport_generated_handling.h").as_posix(),
        "src/ua_securechannel.h",
        "src/server/ua_session.h",
        "src/server/ua_subscription.h",
        "src/pubsub/ua_pubsub_networkmessage.h",
        "src/pubsub/ua_pubsub.h",
        "src/pubsub/ua_pubsub_ns0.h",
        "src/pubsub/ua_pubsub_keystorage.h",
        "src/server/ua_server_async.h",
        "src/server/ua_server_internal.h",
        "src/server/ua_services.h",
        "src/client/ua_client_internal.h",
        "deps/cj5.h",
        "deps/parse_num.h",
        "src/ua_types_encoding_json.h",
        "src/server/ua_discovery.h",
        # lib_sources
        "src/ua_types.c",
        "src/ua_types_encoding_binary.c",
        (gen_inc / "types_generated.c").as_posix(),
        (gen_inc / "transport_generated.c").as_posix(),
        (gen_inc / "statuscodes.c").as_posix(),
        patched_ua_util.as_posix(),
        "src/ua_securechannel.c",
        "src/ua_securechannel_crypto.c",
        "src/server/ua_session.c",
        "src/server/ua_nodes.c",
        "src/server/ua_server.c",
        "src/server/ua_server_ns0.c",
        "src/server/ua_server_ns0_diagnostics.c",
        "src/server/ua_server_config.c",
        "src/server/ua_server_binary.c",
        "src/server/ua_server_utils.c",
        "src/server/ua_server_async.c",
        "src/server/ua_services_view.c",
        "src/server/ua_services_method.c",
        "src/server/ua_services_session.c",
        "src/server/ua_services_attribute.c",
        "src/server/ua_services_discovery.c",
        "src/server/ua_services_subscription.c",
        "src/server/ua_services_monitoreditem.c",
        "src/server/ua_services_securechannel.c",
        "src/server/ua_services_nodemanagement.c",
        "src/pubsub/ua_pubsub_networkmessage.c",
        "src/pubsub/ua_pubsub_eventloop.c",
        "src/pubsub/ua_pubsub_connection.c",
        "src/pubsub/ua_pubsub_dataset.c",
        "src/pubsub/ua_pubsub_writer.c",
        "src/pubsub/ua_pubsub_writergroup.c",
        "src/pubsub/ua_pubsub_reader.c",
        "src/pubsub/ua_pubsub_readergroup.c",
        "src/pubsub/ua_pubsub_manager.c",
        "src/pubsub/ua_pubsub_ns0.c",
        "src/pubsub/ua_pubsub_keystorage.c",
        "src/pubsub/ua_pubsub_securitygroup.c",
        "src/pubsub/ua_pubsub_config.c",
        "src/client/ua_client.c",
        "src/client/ua_client_connect.c",
        "src/client/ua_client_discovery.c",
        "src/client/ua_client_highlevel.c",
        "src/client/ua_client_subscriptions.c",
        "deps/libc_time.c",
        "deps/pcg_basic.c",
        "deps/base64.c",
        "deps/dtoa.c",
        "deps/mp_printf.c",
        "deps/itoa.c",
        "deps/ziptree.c",
        "src/ua_types_lex.c",
        "deps/cj5.c",
        "deps/parse_num.c",
        "src/ua_types_encoding_json.c",
        "src/server/ua_subscription.c",
        "src/server/ua_subscription_monitoreditem.c",
        "src/server/ua_subscription_datachange.c",
        "src/server/ua_discovery.c",
        # plugin_sources
        "plugins/crypto/mbedtls/securitypolicy_mbedtls_common.h",
        "plugins/crypto/mbedtls/securitypolicy_mbedtls_common.c",
        "plugins/ua_log_stdout.c",
        "plugins/ua_accesscontrol_default.c",
        "plugins/ua_nodestore_ziptree.c",
        "plugins/ua_nodestore_hashmap.c",
        "plugins/ua_config_default.c",
        "plugins/ua_config_json.c",
        "plugins/ua_log_syslog.c",
        "plugins/crypto/mbedtls/ua_securitypolicy_basic128rsa15.c",
        "plugins/crypto/mbedtls/ua_securitypolicy_basic256.c",
        "plugins/crypto/mbedtls/ua_securitypolicy_basic256sha256.c",
        "plugins/crypto/mbedtls/ua_securitypolicy_aes128sha256rsaoaep.c",
        "plugins/crypto/mbedtls/ua_securitypolicy_aes256sha256rsapss.c",
        "plugins/crypto/mbedtls/ua_mbedtls_create_certificate.c",
        "plugins/crypto/mbedtls/ua_pki_mbedtls.c",
        "plugins/crypto/ua_pki_none.c",
        "plugins/crypto/ua_securitypolicy_none.c",
        # architecture_headers & architecture_sources
        "arch/common/ua_timer.h",
        "arch/eventloop_common.h",
        "arch/eventloop_posix.h",
        "arch/posix/ua_clock.c",
        "arch/win32/ua_clock.c",
        "arch/common/ua_timer.c",
        "arch/eventloop_common.c",
        "arch/eventloop_posix.c",
        "arch/eventloop_posix_select.c",
        "arch/eventloop_posix_epoll.c",
        "arch/eventloop_posix_tcp.c",
        "arch/eventloop_posix_udp.c",
        "arch/eventloop_posix_interrupt.c",
        "arch/eventloop_posix_eth.c",
    ]
    run_checked([py, "tools/amalgamate.py", OPEN62541_VERSION, out_c.as_posix(), *source_inputs], cwd=src_root)

    # 5. Defensive sanity check on generated header guards & #include (catches backslash path regressions on Windows).
    types_gen_h = (gen_inc / "types_generated.h").read_text(encoding="utf-8", errors="replace")[:2048]
    out_h_head = out_h.read_text(encoding="utf-8", errors="replace")[:2048]
    out_c_head = out_c.read_text(encoding="utf-8", errors="replace")[:2048]
    if "#ifndef TYPES_GENERATED_H_" not in types_gen_h:
        sys.stderr.write("Generated types_generated.h is missing expected #ifndef TYPES_GENERATED_H_ guard\n")
        return 1
    if "\n#ifndef OPEN62541_H_\n#define OPEN62541_H_\n" not in out_h_head:
        sys.stderr.write("Generated open62541.h is missing expected #ifndef OPEN62541_H_ guard\n")
        return 1
    if '\n#include "open62541.h"\n' not in out_c_head:
        sys.stderr.write('Generated open62541.c is missing expected #include "open62541.h"\n')
        return 1

    stamp_file.write_text(expected_stamp + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
