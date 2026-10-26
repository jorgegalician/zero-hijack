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
        case Self.nextID: return DisplayRepresentation(title: "Next")
        case Self.previousID: return DisplayRepresentation(title: "Previous")
        default: return DisplayRepresentation(title: "\(id)")
        }
    }
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Chain") }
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
    static var title: LocalizedStringResource = "Load the chain"
    static var description = IntentDescription("Loads a saved Zero Hijack chain. Unsaved changes to the current one are discarded.")
    static var openAppWhenRun = false

    @Parameter(title: "Chain")
    var chain: ChainEntity

    static var parameterSummary: some ParameterSummary { Summary("Load the chain \(\.$chain)") }

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<String> {
        var buf = [CChar](repeating: 0, count: 512)
        let delta: Int32 = chain.id == ChainEntity.nextID ? 1 : chain.id == ChainEntity.previousID ? -1 : 0
        guard zh_intent_load_chain(chain.id, delta, &buf, Int32(buf.count)) != 0 else {
            throw $chain.needsValueError("There's no saved chain with that name.")
        }
        return .result(value: String(cString: buf))
    }
}

enum ProcessingMode: String, AppEnum {
    case on, off, toggle
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Mode") }
    static var caseDisplayRepresentations: [ProcessingMode: DisplayRepresentation] = [
        .on: "Turn on", .off: "Turn off", .toggle: "Toggle",
    ]
}

struct SetProcessingIntent: AppIntent {
    static var title: LocalizedStringResource = "Processing"
    static var description = IntentDescription("It's the BYPASS button: when off, audio passes without plug-ins and their latency. Returns whether it ends up on.")
    static var openAppWhenRun = false

    @Parameter(title: "Mode", default: .toggle)
    var mode: ProcessingMode

    static var parameterSummary: some ParameterSummary { Summary("\(\.$mode) processing") }

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<Bool> {
        let m: Int32 = mode == .off ? 0 : mode == .on ? 1 : 2
        return .result(value: zh_intent_processing(m) != 0)
    }
}

struct ZeroHijackShortcuts: AppShortcutsProvider {
    static var appShortcuts: [AppShortcut] {
        AppShortcut(intent: SetProcessingIntent(), phrases: ["Toggle \(.applicationName) processing"],
                    shortTitle: "Processing", systemImageName: "waveform")
        AppShortcut(intent: LoadChainIntent(), phrases: ["Load a chain in \(.applicationName)"],
                    shortTitle: "Load chain", systemImageName: "slider.horizontal.3")
    }
}
