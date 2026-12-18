#!/usr/bin/env python3
"""Apply the storage-report hooks to copied source trees.

Every edit is anchored on exact text that must occur exactly once, so a
changed upstream file fails loudly instead of being patched in the wrong
place. Only copies under storage-overhead/build/ are ever modified.

Usage:
  patch_sources.py authbkv  <copy of AuthBKV hello-enclave source>
  patch_sources.py base-lib <copy of the SplinterDB base tree>
  patch_sources.py base-ycsb <copy of the native ycsb-c driver>
"""

import sys
from pathlib import Path

MARKER = "storage-overhead experiment"


def edit(path: Path, anchor: str, replacement: str) -> None:
    text = path.read_text()
    count = text.count(anchor)
    if count != 1:
        raise SystemExit(f"{path}: expected anchor exactly once, found {count}:\n{anchor}")
    path.write_text(text.replace(anchor, replacement))


def append(path: Path, addition: str) -> None:
    text = path.read_text()
    if MARKER in text:
        raise SystemExit(f"{path}: already patched")
    path.write_text(text.rstrip("\n") + "\n\n" + addition)


def include_reports(src: Path) -> None:
    for name, inc in (("btree.c", "storage_report_btree.inc"),
                      ("routing_filter.c", "storage_report_filter.inc"),
                      ("trunk.c", "storage_report_trunk.inc"),
                      ("splinterdb.c", "storage_report_api.inc")):
        append(src / name, f'/* {MARKER} */\n#include "{inc}"\n')


def report_call(indent: str, db: str) -> str:
    return (f'{indent}/* {MARKER} */\n'
            f'{indent}if (props.GetProperty("splinterdb.storage_report", "0") == "1") {{\n'
            f'{indent}  {db}->StorageReport();\n'
            f'{indent}}}\n')


def patch_authbkv(root: Path) -> None:
    include_reports(root / "Common/splinterdb/src")
    enclave = root / "Enclave"
    edit(enclave / "authbekv.h",
         "int authbekv_wait_for_background_tasks();\n",
         "int authbekv_wait_for_background_tasks();\n"
         f"/* {MARKER} */\nint authbekv_storage_report();\n")
    append(enclave / "authbekv.c",
           f"/* {MARKER} */\n"
           "void splinterdb_storage_report(splinterdb *kvs);\n\n"
           "int authbekv_storage_report() {\n"
           "  splinterdb_storage_report(spl);\n"
           "  return 0;\n"
           "}\n")
    edit(enclave / "YCSB-C/core/db.h",
         "  virtual void Close() { }\n",
         "  virtual void Close() { }\n"
         f"  /* {MARKER} */\n  virtual void StorageReport() {{ }}\n")
    edit(enclave / "YCSB-C/db/authbekv_db.h",
         "  void WaitForBackgroundTasks();\n",
         "  void WaitForBackgroundTasks();\n  void StorageReport();\n")
    edit(enclave / "YCSB-C/db/authbekv_db.cpp",
         "void AuthBeKV::WaitForBackgroundTasks()\n{\n"
         "  assert(!authbekv_wait_for_background_tasks());\n}\n",
         "void AuthBeKV::WaitForBackgroundTasks()\n{\n"
         "  assert(!authbekv_wait_for_background_tasks());\n}\n\n"
         f"/* {MARKER} */\n"
         "void AuthBeKV::StorageReport()\n{\n"
         "  int rc = authbekv_storage_report();\n"
         "  (void)rc;\n}\n")
    anchor = '    sgx_printf("Throughput\\t=%f\\n", sum * 1e6 / load_duration);\n  }\n'
    edit(enclave / "YCSB-C/ycsbc.cpp", anchor,
         anchor[:-len("  }\n")] + report_call("    ", "db") + "  }\n")


def patch_base_lib(root: Path) -> None:
    include_reports(root / "src")


def patch_base_ycsb(root: Path) -> None:
    # The driver's old-API branch also serves NeedleDB's SplinterDB, which has
    # this field; the base tree does not.
    edit(root / "db/splinter_db.cc",
         "#ifdef SPLINTERDB_MAX_KEY_SIZE\n"
         '  splinterdb_cfg.authentication_debug_mode = props.GetIntProperty('
         '"splinterdb.authentication_debug_mode") == 1;\n'
         "#endif\n",
         "  /* Removed: the base has no authentication_debug_mode. */\n")
    edit(root / "core/db.h",
         "  virtual void Close() { }\n",
         "  virtual void Close() { }\n"
         f"  /* {MARKER} */\n  virtual void StorageReport() {{ }}\n")
    edit(root / "db/splinter_db.h",
         "  void Init();\n  void Close();\n",
         "  void Init();\n  void Close();\n  void StorageReport();\n")
    append(root / "db/splinter_db.cc",
           f"/* {MARKER} */\n"
           'extern "C" void splinterdb_storage_report(splinterdb *kvs);\n\n'
           "namespace ycsbc {\n"
           "void SplinterDB::StorageReport() { splinterdb_storage_report(spl); }\n"
           "} // namespace ycsbc\n")
    anchor = "    cerr << sum / load_duration / 1000 << endl;\n\n    delete db;\n"
    edit(root / "ycsbc.cc", anchor,
         "    cerr << sum / load_duration / 1000 << endl;\n\n"
         + report_call("    ", "db") + "\n    delete db;\n")


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    kind, root = sys.argv[1], Path(sys.argv[2])
    {"authbkv": patch_authbkv,
     "base-lib": patch_base_lib,
     "base-ycsb": patch_base_ycsb}[kind](root)
    print(f"patched {kind}: {root}")


if __name__ == "__main__":
    main()
