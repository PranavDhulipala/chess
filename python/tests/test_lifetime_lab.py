"""Track 10 lab: the *fixed* bindings of labs/track10/lifetime_lab.cpp.

The unsafe ones read freed memory (undefined behaviour), so they are only run
by labs/track10/lifetime_demo.py, each in its own subprocess.
"""
import gc
import sys
import weakref

import numpy as np
import pytest

lab = pytest.importorskip("lifetime_lab")

START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"


def churn():
    """Free and reallocate a lot, so dangling memory would really be reused."""
    gc.collect()
    return [lab.Game() for _ in range(200)]


def test_copy_survives_the_game():
    game = lab.Game()
    pos = game.current()
    del game
    junk = churn()
    assert pos.fen() == START
    del junk


def test_reference_internal_keeps_the_game_alive():
    game = lab.Game()
    view = game.current_view()
    ref = weakref.ref(game)
    del game
    gc.collect()
    assert ref() is not None, "keep_alive<0, 1>: the view holds the game"
    junk = churn()
    assert view.fen() == START
    del view, junk
    gc.collect()
    assert ref() is None, "and lets it go with the view"


def test_numpy_view_with_the_game_as_base():
    game = lab.Game()
    planes = game.planes()
    assert planes.base is game
    game.play("e2e4")
    assert planes[0, 3, 4] == 1  # a live view: sees the pawn on e4
    del game
    junk = churn()
    assert planes.sum() == 32 and planes[0, 3, 4] == 1
    del junk


def test_unsafe_bindings_exist_but_own_nothing():
    game = lab.Game()
    planes = game.planes_unsafe()
    assert planes.base is not game  # nothing ties the array to the game: that is the bug
    assert sys.getrefcount(game) == 2  # only `game` (and getrefcount's argument)
