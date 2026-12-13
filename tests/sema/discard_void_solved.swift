// Discarding a generic call whose solved result type is () warns; non-Void does not.
func apply<R>(_ body: () -> R) -> R {
    body()
}

func sink() {}

func test() {
    _ = apply { sink() }
    _ = apply { 1 }
}
