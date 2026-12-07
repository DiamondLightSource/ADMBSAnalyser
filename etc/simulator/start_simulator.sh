#!/bin/bash

##### Automated script to start the simulator with necessary configurations.

# Move to the script's directory to ensure relative paths work correctly.
ROOT=$(realpath $(dirname ${0}))
set -xe
cd ${ROOT}

# Activate the venv first:
source ./.venv/bin/activate

# From the repository root, using default ports:
python3 ./labview_simulator.py