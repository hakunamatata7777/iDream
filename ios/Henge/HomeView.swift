import SwiftUI
import UniformTypeIdentifiers

/// Your Mac as you left it, and one big button.
struct HomeView: View {
    @Environment(\.locale) private var interfaceLocale
    @ObservedObject private var machines = Machines.shared
    @ObservedObject private var jit = JITCoordinator.shared
    @ObservedObject private var installer = Installer.shared
    @ObservedObject private var extStorage = ExternalInstallStorage.shared
    @ObservedObject private var moreRam = MoreRamCoordinator.shared
    @Environment(\.openURL) private var openURL
    private enum FolderPicker { case attachExternal, importCopy }

    @Binding var running: VirtualMac?
    @Binding var startInRecovery: Bool
    @Binding var tab: RootView.Tab
    @State private var folderPicker: FolderPicker?
    @State private var jitReady = JITBootstrap.ready
    @State private var chosen: UUID?
    @State private var showMacApps = false
    @AppStorage(MacAppsFeature.key) private var macApps = false

    /// The Mac on show: the one picked, or the one used last.
    private var mac: VirtualMac? {
        if let chosen, let mac = machines.all.first(where: { $0.id == chosen }) { return mac }
        return machines.all.max { ($0.lastUsed ?? $0.added) < ($1.lastUsed ?? $1.added) }
    }

    var body: some View {
        let _ = interfaceLocale
        NavigationStack {
            ScrollView {
                VStack(spacing: 14) {
                    notices
                    if let mac {
                        MacHero(
                            mac: mac,
                            jitReady: jitReady,
                            start: {
                                startInRecovery = false
                                running = machines.all.first(where: { $0.id == mac.id }) ?? mac
                            },
                            startRecovery: {
                                startInRecovery = true
                                running = machines.all.first(where: { $0.id == mac.id }) ?? mac
                            },
                            turnOnJIT: { jit.enable() },
                            refreshDrive: {
                                extStorage.refreshConnection()
                                machines.refreshExternalMachines()
                            },
                            jitNote: jitReady ? nil : (JITBootstrap.lastFailure ?? jit.automaticDescription)
                        )
                        HStack(spacing: 10) {
                            FactTile(title: L10n.text("Disk Usage"), value: mac.isAvailable ? ByteText.string(UInt64(max(mac.bytesUsed, 0))) : L10n.text("Not Connected"))
                            FactTile(title: L10n.text("Location"), value: mac.isExternal ? (mac.externalDriveName ?? L10n.text("External Drive")) : L10n.format("This %@", String(describing: Device.name)))
                            FactTile(title: L10n.text("Last Used"), value: mac.lastUsedText)
                        }
                        others(besides: mac)
                    } else {
                        firstMac
                    }
                }
                .padding(.horizontal, 16)
                .padding(.bottom, 24)
                .deskColumn()
            }
            .background(Desk.page)
            .navigationTitle("iDream")
            .navigationDestination(for: VirtualMac.self) { MacSettingsView(mac: $0) }
            .toolbar {
                ToolbarItem(placement: .primaryAction) {
                    Menu {
                        Button(L10n.text("Install macOS…")) { tab = .install }
                        Button(L10n.text("Open Portable Mac from External Drive…")) { folderPicker = .attachExternal }
                        Button(L10n.text("Import Mac from Computer (Copy Locally)…")) { folderPicker = .importCopy }
                        if macApps { Button(L10n.text("Mac Apps (Experimental)…")) { showMacApps = true } }
                    } label: {
                        Image(systemName: "plus")
                    }
                    .accessibilityLabel(L10n.text("Add or Open Mac"))
                }
            }
            .fileImporter(
                isPresented: Binding(get: { folderPicker != nil }, set: { if !$0 { folderPicker = nil } }),
                allowedContentTypes: [.folder]
            ) { result in
                let activePicker = folderPicker
                folderPicker = nil
                if case let .success(url) = result {
                    switch activePicker {
                    case .attachExternal:
                        if machines.attachExternalDrive(url) > 0,
                           let ext = machines.all.last(where: { $0.isExternal && $0.isAvailable }) {
                            chosen = ext.id
                        }
                    case .importCopy, .none:
                        machines.importFolder(url)
                    }
                }
            }
            .sheet(isPresented: $showMacApps) { MacAppsView() }
            .task {
                var ticks = 0
                while !Task.isCancelled { // the region may be claimed after a hand-off to StikDebug
                    jitReady = JITBootstrap.ready
                    ticks += 1
                    if ticks % 3 == 0, machines.all.contains(where: { $0.isExternal && !$0.isAvailable }) {
                        extStorage.refreshConnection()
                        machines.refreshExternalMachines()
                    }
                    try? await Task.sleep(nanoseconds: 1_000_000_000)
                }
            }
            .onAppear {
                extStorage.refreshConnection()
                machines.refreshExternalMachines()
            }
            .onChange(of: machines.all) { _, list in
                if let chosen, !list.contains(where: { $0.id == chosen }) {
                    self.chosen = nil
                }
            }
        }
    }

    @ViewBuilder private var notices: some View {
        if Device.chipTooOld {
            NoticeRow(symbol: "exclamationmark.triangle.fill", text: Device.chipTooOldText, tint: Desk.bad)
        }
        if moreRam.shouldShowHomeNotice {
            switch moreRam.autoState {
            case .checking:
                NoticeRow(symbol: "memorychip", text: L10n.text("Automatically enabling iDream max memory entitlement…"), tint: Desk.accentLight)
            case .unlockedPendingRefresh:
                Button {
                    if let signer = moreRam.installedSignerApp {
                        openURL(signer.url)
                    } else {
                        moreRam.showSheet = true
                    }
                } label: {
                    NoticeRow(
                        symbol: "checkmark.seal.fill",
                        text: L10n.text("Max memory unlocked with Apple — tap to open signer and Refresh"),
                        trailing: moreRam.installedSignerApp.map { L10n.format("Open %@", String(describing: $0.name)) } ?? L10n.text("View"),
                        tint: Desk.good
                    )
                }
            case .needsTwoFactor:
                Button { moreRam.showSheet = true } label: {
                    NoticeRow(symbol: "lock.shield", text: L10n.text("Two-factor authentication required to unlock max memory"), trailing: L10n.text("Enter Code"), tint: Desk.warn)
                }
            case .needsSetup:
                Button { moreRam.showSheet = true } label: {
                    NoticeRow(symbol: "memorychip", text: L10n.text("Current signature lacks Apple max memory entitlement"), trailing: L10n.text("Enable"), tint: Desk.accentLight)
                }
            case .failed:
                Button { moreRam.showSheet = true } label: {
                    NoticeRow(symbol: "exclamationmark.triangle.fill", text: L10n.text("Max memory unlock incomplete — tap to retry"), trailing: L10n.text("Open"), tint: Desk.warn)
                }
            case .idle, .alreadyActive:
                EmptyView()
            }
        }
        if installer.busy {
            Button { tab = .install } label: {
                NoticeRow(symbol: "arrow.down.circle.fill", text: L10n.format("Installing \"%@\"…", String(describing: installer.machineName)), trailing: L10n.text("View Progress"))
            }
        }
        if let name = machines.importing {
            NoticeRow(symbol: "square.and.arrow.down.fill",
                      text: machines.unpacked > 0 ? L10n.format("Unpacking \"%@\" disk… %.0f%%", name, machines.unpacked * 100) : L10n.format("Importing \"%@\"…", String(describing: name)))
        }
        if let name = machines.moving {
            NoticeRow(symbol: "externaldrive.fill",
                      text: L10n.format("Moving \"%@\"… %.0f%%", name, machines.moved * 100))
        }
        if let name = machines.resizing {
            NoticeRow(symbol: "internaldrive.fill",
                      text: L10n.format("Expanding \"%@\" disk…", String(describing: name)), tint: Desk.accentLight)
        }
        if let name = machines.deleting {
            NoticeRow(symbol: "trash.fill", text: L10n.format("Safely erasing \"%@\"…", String(describing: name)), tint: Desk.warn)
        }
        if let notice = machines.statusNotice {
            Button { machines.statusNotice = nil } label: {
                NoticeRow(symbol: "checkmark.circle.fill", text: notice, trailing: L10n.text("OK"), tint: Desk.good)
            }
        }
        if let error = machines.lastError {
            Button { machines.lastError = nil } label: {
                NoticeRow(symbol: "exclamationmark.triangle.fill", text: error, trailing: L10n.text("Dismiss"), tint: Desk.bad)
            }
        }
    }

    private var firstMac: some View {
        VStack(spacing: 14) {
            Image(systemName: "macwindow.on.rectangle")
                .font(.system(size: 54, weight: .light))
                .foregroundStyle(Desk.accentLight)
                .frame(maxWidth: .infinity)
                .frame(height: 190)
                .background(Desk.raised.opacity(0.5), in: RoundedRectangle(cornerRadius: 18, style: .continuous))
            Text(L10n.text("No Virtual Macs Yet")).font(.system(size: 24, weight: .bold))
            Text(L10n.format("Install macOS directly on this %@ (or an external USB-C SSD), or mount a portable system from another external SSD.", String(describing: Device.name)))
                .font(.system(size: 15)).foregroundStyle(Desk.dim).multilineTextAlignment(.center)
            Button(L10n.text("Install macOS")) { tab = .install }.buttonStyle(DeskButtonStyle())
            Button(L10n.text("Open Portable Mac from External Drive")) { folderPicker = .attachExternal }
                .font(.system(size: 15, weight: .semibold)).foregroundStyle(Desk.accentLight)
            Button(L10n.text("Import Mac from Computer (Copy Locally)")) { folderPicker = .importCopy }
                .font(.system(size: 14, weight: .medium)).foregroundStyle(Desk.dim)
        }
        .padding(14)
        .deskCard(radius: 30)
    }

    @ViewBuilder private func others(besides shown: VirtualMac) -> some View {
        let rest = machines.all.filter { $0.id != shown.id }
        if !rest.isEmpty {
            DeskHeading(L10n.text("Other Macs"))
            VStack(spacing: 0) {
                ForEach(rest) { other in
                    Button { chosen = other.id } label: {
                        HStack {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(other.name).font(.system(size: 16, weight: .medium)).foregroundStyle(Desk.text)
                                Text(L10n.format("%@ · %@ Cores", String(describing: other.summary), String(describing: other.effectiveCPUs)))
                                    .font(.system(size: 13))
                                    .foregroundStyle(other.isExternal && !other.isAvailable ? Desk.bad : Desk.dim)
                            }
                            Spacer()
                            Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(Desk.faint)
                        }
                        .padding(.horizontal, 17)
                        .padding(.vertical, 12)
                        .contentShape(Rectangle())
                    }
                    if other.id != rest.last?.id { Rectangle().fill(Desk.hairline).frame(height: 0.5) }
                }
            }
            .deskCard()
        }
    }
}

extension VirtualMac {
    var bytesUsed: Int64 {
        guard isAvailable else { return 0 }
        let values = try? disk.resourceValues(forKeys: [.totalFileAllocatedSizeKey, .fileSizeKey])
        if let allocated = values?.totalFileAllocatedSize, allocated > 0 {
            return Int64(allocated)
        }
        if let size = values?.fileSize, size > 0 {
            return Int64(size)
        }
        return 0
    }

    var lastUsedText: String {
        guard let lastUsed else { return L10n.text("Never") }
        if Calendar.current.isDateInToday(lastUsed) { return L10n.text("Today") }
        if Calendar.current.isDateInYesterday(lastUsed) { return L10n.text("Yesterday") }
        return lastUsed.formatted(.dateTime.month(.abbreviated).day().locale(AppLanguage.current.locale))
    }

    var summary: String {
        var parts: [String] = []
        if let osName { parts.append(osName) }
        parts.append(adaptsToHost ? L10n.format("Auto %@", String(describing: GuestRAMBudget.text(effectiveRAMMB))) : GuestRAMBudget.text(ramMB))
        if isExternal {
            parts.append(isAvailable ? L10n.format("External (%@)", String(describing: externalDriveName ?? L10n.text("Drive"))) : L10n.text("Drive Disconnected"))
        }
        return parts.joined(separator: " · ")
    }
}

/// The picture of the Mac, its name, and Start.
private struct MacHero: View {
    @Environment(\.locale) private var interfaceLocale
    let mac: VirtualMac
    let jitReady: Bool
    let start: () -> Void
    let startRecovery: () -> Void
    let turnOnJIT: () -> Void
    let refreshDrive: () -> Void
    let jitNote: String?

    var body: some View {
        let _ = interfaceLocale
        VStack(spacing: 0) {
            NavigationLink(value: mac) {
                VStack(spacing: 0) {
                    preview
                    HStack {
                        Text(mac.name).font(.system(size: 24, weight: .bold)).foregroundStyle(Desk.text).lineLimit(1)
                        Spacer()
                        if mac.isExternal {
                            Text(mac.isAvailable ? L10n.text("External SSD") : L10n.text("Not Connected"))
                                .font(.system(size: 13, weight: .semibold))
                                .foregroundStyle(mac.isAvailable ? Desk.accentLight : Desk.bad)
                                .padding(.horizontal, 11)
                                .padding(.vertical, 5)
                                .background((mac.isAvailable ? Desk.accentLight : Desk.bad).opacity(0.13), in: Capsule())
                        }
                        Text(jitReady ? L10n.text("JIT Ready") : L10n.text("JIT Off"))
                            .font(.system(size: 13, weight: .semibold))
                            .foregroundStyle(jitReady ? Desk.good : Desk.warn)
                            .padding(.horizontal, 11)
                            .padding(.vertical, 5)
                            .background((jitReady ? Desk.good : Desk.warn).opacity(0.13), in: Capsule())
                        Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(Desk.faint)
                    }
                    .padding(.top, 15)
                    .padding(.horizontal, 5)
                    Text(L10n.format("%@ · %@ Cores", String(describing: mac.summary), String(describing: mac.effectiveCPUs)))
                        .font(.system(size: 15))
                        .foregroundStyle(mac.isExternal && !mac.isAvailable ? Desk.bad : Desk.dim)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 5)
                        .padding(.top, 3)
                }
            }
            .buttonStyle(.plain)
            if jitReady {
                if mac.isExternal && !mac.isAvailable {
                    Text(L10n.format("Connect \"%@\" to start this Mac, or tap the banner above to reconnect the folder.", String(describing: mac.externalDriveName ?? L10n.text("External Drive"))))
                        .font(.system(size: 13))
                        .foregroundStyle(Desk.bad)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 5)
                        .padding(.top, 10)
                    Button(action: refreshDrive) {
                        Label(L10n.format("Re-detect \"%@\"", String(describing: mac.externalDriveName ?? L10n.text("External Drive"))), systemImage: "externaldrive.badge.exclamationmark")
                    }
                    .buttonStyle(DeskButtonStyle(enabled: false))
                    .padding(.top, 12)
                } else {
                    if let notice = Device.memoryBudget.notice(for: mac.effectiveRAMMB), notice.isHighRisk {
                        Label(L10n.text(notice.text), systemImage: "exclamationmark.triangle.fill")
                            .font(.system(size: 13))
                            .foregroundStyle(Desk.bad)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 5)
                            .padding(.top, 10)
                    }
                    Button(action: start) {
                        if InstantResume.enabled && InstantResume.hasSave(for: mac) {
                            Label(L10n.text("Resume"), systemImage: "play.fill")
                        } else {
                            Label(L10n.text("Start"), systemImage: "play.fill")
                        }
                    }
                    .buttonStyle(DeskButtonStyle())
                    .padding(.top, 15)
                    Button(action: startRecovery) {
                        Label(L10n.text("Start in Recovery Mode"), systemImage: "wrench.and.screwdriver")
                            .font(.system(size: 14, weight: .semibold))
                            .foregroundStyle(Desk.accentLight)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 8)
                    }
                    .buttonStyle(.plain)
                    .padding(.top, 4)
                }
            } else {
                if let jitNote {
                    Text(L10n.text(jitNote)).font(.system(size: 13)).foregroundStyle(Desk.dim)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 5)
                        .padding(.top, 10)
                }
                Button(L10n.text("Enable JIT"), action: turnOnJIT)
                    .buttonStyle(DeskButtonStyle())
                    .padding(.top, 15)
            }
        }
        .padding(14)
        .deskCard(radius: 30)
    }

    @ViewBuilder private var preview: some View {
        ZStack {
            Desk.raised.opacity(0.5)
            if mac.isAvailable, let image = UIImage(contentsOfFile: MacPreview.file(for: mac).path) {
                Image(uiImage: image).resizable().aspectRatio(contentMode: .fill)
            } else {
                Image(systemName: mac.isExternal && !mac.isAvailable ? "externaldrive.badge.exclamationmark" : "macwindow.on.rectangle")
                    .font(.system(size: 46, weight: .light))
                    .foregroundStyle(mac.isExternal && !mac.isAvailable ? Desk.bad : Desk.faint)
            }
        }
        .aspectRatio(mac.aspect, contentMode: .fit)
        .clipShape(RoundedRectangle(cornerRadius: 18, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 18, style: .continuous).stroke(Desk.hairline, lineWidth: 0.5))
        .accessibilityHidden(true)
    }
}

private struct FactTile: View {
    @Environment(\.locale) private var interfaceLocale
    let title: String
    let value: String
    var body: some View {
        let _ = interfaceLocale
        VStack(alignment: .leading, spacing: 3) {
            Text(L10n.text(title)).font(.system(size: 13)).foregroundStyle(Desk.dim)
            Text(value).font(.system(size: 21, weight: .bold)).foregroundStyle(Desk.text).lineLimit(1).minimumScaleFactor(0.7)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(15)
        .deskCard()
    }
}

struct NoticeRow: View {
    @Environment(\.locale) private var interfaceLocale
    let symbol: String
    let text: String
    var trailing: String?
    var tint: Color = Desk.accentLight

    var body: some View {
        let _ = interfaceLocale
        HStack(spacing: 11) {
            Image(systemName: symbol).foregroundStyle(tint)
            Text(L10n.text(text)).font(.system(size: 15)).foregroundStyle(Desk.text).multilineTextAlignment(.leading)
            Spacer(minLength: 4)
            if let trailing { Text(L10n.text(trailing)).font(.system(size: 15, weight: .semibold)).foregroundStyle(Desk.accentLight) }
        }
        .padding(14)
        .deskCard()
    }
}
