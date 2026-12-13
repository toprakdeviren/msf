func scale(_ xs: [Double], by factor: Double = 2) -> [Double] { xs.map { $0 * factor } }
let values = scale([1, 2.5])
let total: Double? = values.reduce(0, +)
let label = "total: \(total ?? 0)"
let bad: Int = label
