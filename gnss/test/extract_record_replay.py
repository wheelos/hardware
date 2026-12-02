#!/usr/bin/env python3
"""Extract a private CGI230 replay without modifying the source records.

Requires cyber_record; pass ordered record segments and an unused output path.
CorrectedImu's recorded field 4 is translated to the current field 2 only in
this comparison fixture. This does not make the two wire schemas compatible.
"""

import argparse
import os
import struct
from collections import Counter

from cyber_record.record import Record

TOPICS = {
    "/apollo/sensor/gnss/raw_data": 0,
    "/apollo/sensor/gnss/best_pose": 1,
    "/apollo/sensor/gnss/heading": 2,
    "/apollo/sensor/gnss/rtk_obs": 3,
    "/apollo/sensor/gnss/imu": 4,
    "/apollo/sensor/gnss/corrected_imu": 5,
    "/apollo/sensor/gnss/rtcm_data": 6,
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, help="new private output file")
    parser.add_argument("records", nargs="+", help="ordered Cyber record segments")
    args = parser.parse_args()
    counts = Counter()
    last_end = None
    fd = os.open(args.output, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    with os.fdopen(fd, "wb") as out:
        for path in args.records:
            with Record(path) as record:
                start, end = record.get_start_time(), record.get_end_time()
                if last_end is not None and start < last_end:
                    raise ValueError(
                        f"record segments overlap or are out of order: {path}"
                    )
                last_end = end
                for topic, message, _ in record.read_messages(topics=list(TOPICS)):
                    kind = TOPICS[topic]
                    if kind == 3 and message.receiver_id != 0:
                        kind = 7
                    payload = (
                        message.data if kind in (0, 6) else message.SerializeToString()
                    )
                    if kind == 5 and message.HasField("measurement_time"):
                        field = message.DESCRIPTOR.fields_by_name["measurement_time"]
                        if field.number == 4:
                            payload += struct.pack("<Bd", 0x11, message.measurement_time)
                        elif field.number != 2:
                            raise ValueError(
                                "unsupported CorrectedImu measurement_time field"
                            )
                    out.write(struct.pack("<BI", kind, len(payload)))
                    out.write(payload)
                    counts[topic] += 1
    for topic, count in sorted(counts.items()):
        print(f"{topic}: {count}")


if __name__ == "__main__":
    main()
