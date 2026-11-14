#!/usr/bin/python3
# Example processing program: copy stdin to stdout, swapping uppercase and
# lowercase letters. Supplied by the course.

import sys
sys.stdout.write(sys.stdin.read().swapcase())
