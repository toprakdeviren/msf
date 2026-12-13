// Reproducer: unselected property-wrapper twin must not leak across trial rollback:
// Unselected instance candidate `$x` in `Holder.$x` unifies `Holder.x`'s unbound type variable
// with a trial-allocated `Inner<W>`. `undo_trial` shrinks `ntypes` without unbinding it, so the
// winning candidate `OtherWrap` overwrites that reused slot with `String`, corrupting `h.x`.
// swiftc -typecheck: 0 errors (`h.x` is `Inner<Int>`, `probe` is `(String, String)`).

struct Inner<T> { var v: T }

@propertyWrapper
struct Wrap<T> {
    var wrappedValue: Inner<T>
    var projectedValue: Bool { true }
}

@propertyWrapper
struct OtherWrap<U> {
    var wrappedValue: U
    var projectedValue: (String, String) { ("", "") }
}

func makeWrapped(_ n: Int) -> Inner<Int> { Inner(v: n) }
func makeWrapped(_ s: String) -> Inner<String> { Inner(v: s) }

let probe = Holder.$x

struct Holder {
    @Wrap var x = makeWrapped(1)
    @OtherWrap static var x = 1
}

func test(_ h: Holder) {
    let _: Inner<Int> = h.x
    let _: (String, String) = probe
}
