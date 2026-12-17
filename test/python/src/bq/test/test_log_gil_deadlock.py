# Copyright (C) 2026 Tencent.
# BQLOG is licensed under the Apache License, Version 2.0.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.

"""
create_log, reset_config and set_appender_enable must not hold the GIL while they wait for a log lock
that a thread holds while it waits for the GIL in a console callback. A hang keeps the GIL, so each runs in a child process.
"""

import subprocess
import sys
from bq.test.test_base import test_base
from bq.test.test_result import test_result

TIMEOUT_SECONDS = 60

CHILD_SCRIPT = r'''
import sys
import threading
import time
from bq.log import log

mode, case = sys.argv[1:]
config = ("log.thread_mode=" + mode + "\n"
          "appenders_config.Console.type=console\n"
          "appenders_config.Console.levels=[all]\n")

callbacks = [0]
cb = lambda *args: callbacks.__setitem__(0, callbacks[0] + 1)
log.set_console_buffer_enable(False)
log.register_console_callback(cb)
log_inst = log.create_log("gil_deadlock_log", config)
if case == "self_unregister":
    done = threading.Event()

    def once(*args):
        log.register_console_callback(None)
        done.set()

    log.register_console_callback(once)
    log_inst.info("unregister")
    if not done.wait(5):
        raise RuntimeError("callback could not unregister itself")
    sys.exit(0)

stop = threading.Event()


def writer():
    i = 0
    while not stop.is_set():
        log_inst.info("hello %d", i)
        i += 1
        if (i & 7) == 0:
            time.sleep(0.001)


writer_thread = threading.Thread(target=writer)
writer_thread.start()
while callbacks[0] == 0:
    time.sleep(0.01)
for _ in range(100):
    log_inst.reset_config(config)
for _ in range(100):
    log.create_log("gil_deadlock_log", config)
for _ in range(100):
    log_inst.set_appender_enable("Console", True)
for _ in range(50):
    log.register_console_callback(None)
    log.register_console_callback(cb)
for _ in range(50):
    log.get_log_by_name("gil_deadlock_log")
stop.set()
writer_thread.join()
if case == "unregister":
    log.register_console_callback(None)
else:
    for j in range(64):
        log_inst.info("exit %d", j)
'''


class test_log_gil_deadlock(test_base):
    def __init__(self, name):
        super().__init__(name)

    def test(self):
        result = test_result()
        for mode, case in (("sync", "self_unregister"), ("async", "self_unregister"),
                           ("async", "unregister"), ("sync", "unregister"), ("async", "exit")):
            label = "{} {}".format(mode, case)
            try:
                completed = subprocess.run([sys.executable, "-", mode, case], input=CHILD_SCRIPT.encode("utf-8"),
                                           timeout=TIMEOUT_SECONDS)
                result.add_result(completed.returncode == 0,
                    "{} log: calls finish while a console callback is running, exit code {}".format(
                        label, completed.returncode))
            except subprocess.TimeoutExpired:
                result.add_result(False,
                    "{} log: console callback timed out".format(label))
        return result
