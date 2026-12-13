import Combine
func use(model: Model) {
    let a: String = model.$count
    let b: String = model.count
    let c: Int = model.$name
    let d: Int = model.name
    let e: String = model.$items
    let f: String = model.items
    model.count += 1
    model.$count.sink { print($0 + 1) }.cancel()
}
