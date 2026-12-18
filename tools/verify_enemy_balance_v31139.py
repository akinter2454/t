#!/usr/bin/env python3
"""Compatibility entry point: difficulty was rebalanced in v3.113.13."""
from pathlib import Path
import runpy
runpy.run_path(str(Path(__file__).with_name('verify_enemy_balance_v311313.py')), run_name='__main__')
