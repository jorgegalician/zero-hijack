// Zero Hijack's actions in the Shortcuts app: load a saved chain, load a scene, and turn bypass on or off.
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

private func sceneNames() -> [String] {
    var names: [String] = []
    var buf = [CChar](repeating: 0, count: 512)
    for i in 0..<zh_intent_scene_count() where zh_intent_scene_name(i, &buf, Int32(buf.count)) != 0 {
        names.append(String(cString: buf))
    }
    return names
}

struct SceneEntity: AppEntity {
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
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Scene") }
    static var defaultQuery = SceneQuery()
}

struct SceneQuery: EntityQuery {
    @MainActor
    func entities(for identifiers: [String]) async throws -> [SceneEntity] {
        identifiers.map { SceneEntity(id: $0) }
    }
    @MainActor
    func suggestedEntities() async throws -> [SceneEntity] {
        sceneNames().map { SceneEntity(id: $0) } + [SceneEntity(id: SceneEntity.nextID), SceneEntity(id: SceneEntity.previousID)]
    }
}

struct LoadSceneIntent: AppIntent {
    static var title: LocalizedStringResource = "Load the scene"
    static var description = IntentDescription("Recalls a saved Zero Hijack scene: its routing and every chain. Unsaved changes to the current one are discarded.")
    static var openAppWhenRun = false

    @Parameter(title: "Scene")
    var scene: SceneEntity

    static var parameterSummary: some ParameterSummary { Summary("Load the scene \(\.$scene)") }

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<String> {
        var buf = [CChar](repeating: 0, count: 512)
        let delta: Int32 = scene.id == SceneEntity.nextID ? 1 : scene.id == SceneEntity.previousID ? -1 : 0
        guard zh_intent_load_scene(scene.id, delta, &buf, Int32(buf.count)) != 0 else {
            throw $scene.needsValueError("There's no saved scene with that name.")
        }
        return .result(value: String(cString: buf))
    }
}

enum BypassMode: String, AppEnum {
    case on, off, toggle
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Mode") }
    static var caseDisplayRepresentations: [BypassMode: DisplayRepresentation] = [
        .on: "Turn on", .off: "Turn off", .toggle: "Toggle",
    ]
}

struct SetBypassIntent: AppIntent {
    static var title: LocalizedStringResource = "Bypass"
    static var description = IntentDescription("It's the window's Bypass button: when on, audio passes without plug-ins and their latency. Returns whether bypass ends up on.")
    static var openAppWhenRun = false

    @Parameter(title: "Mode", default: .toggle)
    var mode: BypassMode

    static var parameterSummary: some ParameterSummary { Summary("\(\.$mode) bypass") }

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<Bool> {
        let m: Int32 = mode == .off ? 0 : mode == .on ? 1 : 2
        return .result(value: zh_intent_bypass(m) != 0)
    }
}

// The older "Processing" action means the opposite of Bypass ("Turn on" was processing on). Shortcuts people already built
// with it keep working, but it is no longer offered: the Bypass action replaces it.
enum ProcessingMode: String, AppEnum {
    case on, off, toggle
    static var typeDisplayRepresentation: TypeDisplayRepresentation { TypeDisplayRepresentation(name: "Mode") }
    static var caseDisplayRepresentations: [ProcessingMode: DisplayRepresentation] = [
        .on: "Turn on", .off: "Turn off", .toggle: "Toggle",
    ]
}

struct SetProcessingIntent: AppIntent {
    static var title: LocalizedStringResource = "Processing"
    static var description = IntentDescription("Replaced by the Bypass action. When off, audio passes without plug-ins and their latency. Returns whether it ends up on.")
    static var openAppWhenRun = false
    static var isDiscoverable: Bool { false }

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
        AppShortcut(intent: SetBypassIntent(), phrases: ["Toggle \(.applicationName) bypass"],
                    shortTitle: "Bypass", systemImageName: "waveform")
        AppShortcut(intent: LoadChainIntent(), phrases: ["Load a chain in \(.applicationName)"],
                    shortTitle: "Load chain", systemImageName: "slider.horizontal.3")
        AppShortcut(intent: LoadSceneIntent(), phrases: ["Load a scene in \(.applicationName)"],
                    shortTitle: "Load scene", systemImageName: "square.stack.3d.up")
    }
}
