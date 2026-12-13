// Keys of no one type in a nested dictionary literal are AnyHashable (no diagnostic of the literal itself)
let nested = [[1: "a", "b": "c"]]
let wrong: Int = nested[0]
let values = [["a": 1, "b": "x"]]
let wrongValues: Int = values[0]
