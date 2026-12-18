# Copyright (C) 2026 Tencent.
# BQLOG is licensed under the Apache License, Version 2.0.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""
A console log entry written without a callback must not leave its metadata in
thread-local state for a later console message emitted by BqLog itself.
"""

from bq.defs.log_level import log_level
from bq.log import log
from bq.test.test_base import test_base
from bq.test.test_result import test_result


class test_log_console_stale_state(test_base):
    def __init__(self, name):
        super().__init__(name)

    def test(self):
        result = test_result()
        config = (
            "log.thread_mode=sync\n"
            "appenders_config.Console.type=console\n"
            "appenders_config.Console.levels=[all]\n"
        )
        log.set_console_buffer_enable(False)
        log_inst = log.create_log("console_stale_state_log", config)
        result.add_result(log_inst.is_valid(), "the console state test log is valid")

        # No callback is installed, so the dispatcher never consumes the
        # metadata written for this entry.
        log_inst.info("B" * 400)

        seen = []

        def on_console(cb_log_id, cb_category_idx, cb_level, cb_content):
            seen.append((cb_log_id, cb_category_idx, cb_level, cb_content))

        log.register_console_callback(on_console)
        # An unknown type makes BqLog print its own warning, which is not a
        # log entry and must not inherit the previous entry's id or length.
        log.reset_base_dir(9, "x")
        log.register_console_callback(None)
        log.set_console_buffer_enable(True)

        result.add_result(len(seen) == 1, "the internal console warning reached the callback")
        if seen:
            cb_log_id, cb_category_idx, cb_level, cb_content = seen[0]
            result.add_result(cb_log_id == 0, "the console warning does not reuse the previous log id")
            result.add_result(
                cb_category_idx == 0 and cb_level == log_level.warning,
                "the console warning has no log category and keeps its warning level",
            )
            result.add_result(
                cb_content == "[reset_base_dir] unknown base dir type:9",
                "the console warning is passed with its own length",
            )
        return result
