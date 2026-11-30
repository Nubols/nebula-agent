import argparse
import csv
import sys

from formatting import duration_text


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("seconds", nargs="+", type=float)
    args = parser.parse_args()
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["seconds"])
    for value in args.seconds:
        writer.writerow([duration_text(value)])


if __name__ == "__main__":
    main()
