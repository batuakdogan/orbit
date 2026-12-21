"""Verify the offline preprocessing dependencies without propagating an orbit."""

import numpy as np
from sgp4.api import jday
from skyfield.api import load


def test_time_helpers_agree_on_elapsed_days_offline() -> None:
    timescale = load.timescale(builtin=True)
    hours = [0, 6, 12, 18]
    times = timescale.utc(2026, 1, 1, hours)
    julian_days = [sum(jday(2026, 1, 1, hour, 0, 0)) for hour in hours]

    # Compare intervals within a day, since TT and UTC have different origins.
    np.testing.assert_array_equal(np.diff(times.tt), np.diff(julian_days))
