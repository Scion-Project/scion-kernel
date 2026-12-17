"""gate py/phase.py: which wallpaper phase a shot's phone clock falls in (see shotjudge.py, thresholds.json shot_phases).

Windows are whole hours, inclusive, wrapping past midnight: day [9, 16] is 09:00-16:59. When the wallpaper changes
between phases (dusk, dawn) is not measured, so a shot outside every window, or within guard_min minutes of a window's
edge, is INCONCLUSIVE: judged against neither set (parent's rule, 17 Dec: report it, neither PASS nor FAIL).
"""
import re


def windows(shot_phases):
    return {k: v for k, v in shot_phases.items() if not k.startswith('_')}


def phase_of(clock, shot_phases):
    """-> (phase, why): phase None and why set when no phase can be judged; why starts with 'INCONCLUSIVE' near an edge."""
    m = re.search(r'\b(\d{1,2}):(\d{2})\b', clock or '')
    if not m: return None, 'no phone clock recorded with the shots'
    t = int(m.group(1)) * 60 + int(m.group(2)); g = int(shot_phases.get('_guard_min', 0))
    for p, (a, b) in windows(shot_phases).items():
        lo, hi = a * 60, (b + 1) * 60                      # [lo, hi) minutes, hi may pass midnight
        if hi <= lo: hi += 24 * 60
        tt = t + 24 * 60 if t < lo else t
        if lo <= tt < hi:
            edge = min(tt - lo, hi - tt)
            if edge < g:
                return None, 'INCONCLUSIVE: phone clock %s is %d min from the %s window edge (< %d min; phase changes unmeasured)' % (clock, edge, p, g)
            return p, None
    return None, 'INCONCLUSIVE: phone clock %s is outside every phase window %s (dusk/dawn, unmeasured)' % (clock, windows(shot_phases))
