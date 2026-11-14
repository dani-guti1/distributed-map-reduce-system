#!/bin/bash
# Example processing program: ignore the block and create an empty file in /tmp
# named after the user and the current time. Supplied by the course.
touch /tmp/$USER-$(date --iso-8601=ns).txt
