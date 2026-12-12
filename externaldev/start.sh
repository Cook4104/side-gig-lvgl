#!/usr/bin/env bash

if ! command -v python3 >/dev/null 2>&1; then
  echo "Python3 is not installed."
  exit 1
fi

python3 -m pip install -r requirements.txt

if [ $? -ne 0 ]; then
  echo "Failed to install requirements."
  exit 1
fi

python ./transcriber.py
