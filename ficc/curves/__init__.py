from importlib import import_module
from typing import TYPE_CHECKING, Any

__all__ = [
    "KoreaBenchmarkQuotes",
    "build_korea_benchmark_discount_curve",
    "zero_rates_from_curve",
]

if TYPE_CHECKING:
    from ficc.curves.korea_government_zero_curve import (
        KoreaBenchmarkQuotes,
        build_korea_benchmark_discount_curve,
        zero_rates_from_curve,
    )


def __getattr__(name: str) -> Any:
    if name in __all__:
        mod = import_module("ficc.curves.korea_government_zero_curve")
        return getattr(mod, name)
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")
