func zeroParam() -> Int { 1 }
func unlabeled(_ x: Int) -> Int { x }
func labeled(value x: Int) -> Int { x }
func voidFn() {}
func optVoidFn() -> Void? { nil }
@discardableResult func discardable() -> Int { 1 }
func neverFn() -> Never { fatalError() }

struct Holder {
    func item() -> Int { 1 }
    func noop() {}
    var computed: Int {
        get { zeroParam() }
    }
    var shorthand: Int { zeroParam() }
}

func takesVoid(_ f: () -> Void) {}
func takesInt(_ f: () -> Int) {}

func returning() -> Int {
    zeroParam()
}

func explicitVoid() -> Void {
    zeroParam()
}

func test(_ h: Holder?) {
    zeroParam()
    unlabeled(1)
    labeled(value: 2)
    voidFn()
    optVoidFn()
    discardable()
    h?.noop()
    h?.item()
    _ = zeroParam()
    takesVoid { zeroParam() }
    takesInt { zeroParam() }
    let _ = if true { zeroParam() } else { unlabeled(3) }
    if true {
        zeroParam()
    }
    neverFn()
}
