#!/usr/bin/env python3
"""P5.2F: keep the protocol v2 model headers in the Arduino sketch folders
identical to include/ (Arduino compiles only a sketch's own folder).

  python tools/sync_node_headers.py          copy include/ -> sketch folders
  python tools/sync_node_headers.py --check  exit 1 on any missing/different copy

Never touches key files or any header not listed below.
"""
import filecmp, os, shutil, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COPIES = {
    "nodes/grid_bridge": ["grid_scheduler.h", "grid_protocol_v2.h", "grid_lease.h", "grid_survey_store.h", "grid_records.h", "grid_v2_mac.h"],
    "nodes/grid_node":   ["grid_scheduler.h", "grid_protocol_v2.h", "grid_lease.h", "grid_records.h", "grid_v2_mac.h"],
}

def main(argv):
    check = "--check" in argv[1:]
    bad = 0
    for sketch, names in COPIES.items():
        for name in names:
            src = os.path.join(ROOT, "include", name)
            dst = os.path.join(ROOT, sketch, name)
            same = os.path.exists(dst) and filecmp.cmp(src, dst, shallow=False)
            if same:
                continue
            if check:
                print("DRIFT %s/%s" % (sketch, name)); bad += 1
            else:
                shutil.copyfile(src, dst); print("copied %s/%s" % (sketch, name))
    if check:
        print("header check %s" % ("FAIL" if bad else "PASS"))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
