#!/bin/sh
cd "$(dirname "$0")" || exit 1
if [ ! -f .venv/ready ]; then
  python3 -m venv .venv && .venv/bin/python -m pip install -r requirements.txt && touch .venv/ready || exit 1
fi
exec .venv/bin/python -m angelia "$@"
