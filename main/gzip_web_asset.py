import gzip
import sys
from pathlib import Path


source = Path(sys.argv[1])
destination = Path(sys.argv[2])
destination.write_bytes(gzip.compress(source.read_bytes(), compresslevel=9, mtime=0))
