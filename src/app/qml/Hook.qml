import QtQuick
import WinShun

// One of the style's parts (themes/README.md), drawn here at this item's
// place and size: `part` is a hook of Theme.look (Theme.look.keySurface, …),
// the rest is the state the part draws. State storage, part instantiation,
// and property forwarding live in C++ (StyleHook); only `out()` and `call()`
// stay in QML so caller bindings capture the part's output signals natively.
StyleHook {
    function out(name: string, fallback: var): var {
        const it = item
        if (!it)
            return fallback
        const value = it[name]
        return value === undefined ? fallback : value
    }
    function call(name: string, args: var, fallback: var): var {
        const it = item
        if (!it || typeof it[name] !== "function")
            return fallback
        return it[name].apply(it, args)
    }
}
