// Zero Hijack's actions in the Shortcuts app: load a saved chain, and turn processing on or off.
import AppIntents
import Foundation

private func chainNames() -> [String] {
    var names: [String] = []
    var buf = [CChar](repeating: 0, count: 512)
    for i in 0..<zh_intent_chain_count() where zh_intent_chain_name(i, &buf, Int32(buf.count)) != 0 {
        names.append(String(cString: buf))
    }
    return names
}

struct ChainEntity: AppEntity {
    static let nextID = "__next__"
    static let previousID = "__previous__"

    let id: String
    var displayRepresentation: DisplayRepresentation {
        switch id {
        case Self.nextID: return DisplayRepresentation(title: "Siguiente")
        case Self.previousID: return DisplayRepresentation(title: "Anterior")
        default: return DisplayRepresentation(title: "\(id)")
        }
    }
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Cadena") }
    static var defaultQuery = ChainQuery()
}

struct ChainQuery: EntityQuery {
    @MainActor
    func entities(for identifiers: [String]) async throws -> [ChainEntity] {
        identifiers.map { ChainEntity(id: $0) }
    }
    @MainActor
    func suggestedEntities() async throws -> [ChainEntity] {
        chainNames().map { ChainEntity(id: $0) } + [ChainEntity(id: ChainEntity.nextID), ChainEntity(id: ChainEntity.previousID)]
    }
}

struct LoadChainIntent: AppIntent {
    static var title: LocalizedStringResource = "Cargar la cadena"
    static var description = IntentDescription("Carga una cadena guardada de Zero Hijack. Si la actual tenía cambios sin guardar, se descartan.")
    static var openAppWhenRun = false

    @Parameter(title: "Cadena")
    var chain: ChainEntity

    static var parameterSummary: some ParameterSummary { Summary("Cargar la cadena \(\.$chain)") }

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<String> {
        var buf = [CChar](repeating: 0, count: 512)
        let delta: Int32 = chain.id == ChainEntity.nextID ? 1 : chain.id == ChainEntity.previousID ? -1 : 0
        guard zh_intent_load_chain(chain.id, delta, &buf, Int32(buf.count)) != 0 else {
            throw $chain.needsValueError("No hay ninguna cadena guardada con ese nombre.")
        }
        return .result(value: String(cString: buf))
    }
}

enum ProcessingMode: String, AppEnum {
    case on, off, toggle
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Modo") }
    static var caseDisplayRepresentations: [ProcessingMode: DisplayRepresentation] = [
        .on: "Activar", .off: "Desactivar", .toggle: "Alternar",
    ]
}

struct SetProcessingIntent: AppIntent {
    static var title: LocalizedStringResource = "Procesamiento"
    static var description = IntentDescription("Es el botón BYPASS: desactivado, el audio pasa sin plugins y sin su latencia. Devuelve si queda activado.")
    static var openAppWhenRun = false

    @Parameter(title: "Modo", default: .toggle)
    var mode: ProcessingMode

    static var parameterSummary: some ParameterSummary { Summary("\(\.$mode) el procesamiento") }

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<Bool> {
        let m: Int32 = mode == .off ? 0 : mode == .on ? 1 : 2
        return .result(value: zh_intent_processing(m) != 0)
    }
}

struct ZeroHijackShortcuts: AppShortcutsProvider {
    static var appShortcuts: [AppShortcut] {
        AppShortcut(intent: SetProcessingIntent(), phrases: ["Alternar el procesamiento de \(.applicationName)"],
                    shortTitle: "Procesamiento", systemImageName: "waveform")
        AppShortcut(intent: LoadChainIntent(), phrases: ["Cargar una cadena en \(.applicationName)"],
                    shortTitle: "Cargar cadena", systemImageName: "slider.horizontal.3")
    }
}
