// A write through a protocol's member (`c0.order = 1`, c0 of a `C: P`) changes c0: not said
// never mutated (a class-bound protocol's is not told apart: not said either)
protocol HasOrder { var order: Int { get set } }
func f<C: HasOrder>(_ c: C) -> Int { var c0 = c; c0.order = 1; return c0.order }
func g(_ c: any HasOrder) -> Int { var c0 = c; c0.order = 1; return c0.order }
protocol RefOrder: AnyObject { var order: Int { get set } }
func h<C: RefOrder>(_ c: C) -> Int { var c0 = c; c0.order = 1; return c0.order }
