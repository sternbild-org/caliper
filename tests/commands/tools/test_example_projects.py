"""An install probe owns the example directory it actually configures."""

import unittest
from pathlib import Path

from tools.docs.bound_examples import copied_projects


class ExampleProjects(unittest.TestCase):
    def test_copy_needs_a_matching_configure_step(self):
        copy = 'file(COPY "${CALIPER_SOURCE_DIR}/examples/host/" DESTINATION "${src}")\n'
        configure = 'run("Configure" "${CMAKE_COMMAND}" -S "${src}" -B "${build}")'
        self.assertEqual(list(copied_projects(copy + configure)), [Path("examples/host")])
        self.assertFalse(list(copied_projects(copy + configure.replace("src", "other"))))
