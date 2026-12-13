// The branches of a ternary that are collection literals (`c ? [.a] : []`) join in what the
// place around them tells (OS, [UInt32]), not in [Any] as the elements of nested literals do
struct OS: OptionSet { let rawValue: Int; static let a = OS(rawValue: 1) }
func t1(_ o: Int) -> OS { o & 1 != 0 ? [.a] : [] }
func t4(_ b: Bool) -> [Int] { b ? [1] : [] }
func t5(_ b: Bool) -> OS { b ? [.a] : [.a] }
func t6(_ b: Bool) -> OS { b ? .a : [] }
let n = [[1], ["a"]]
