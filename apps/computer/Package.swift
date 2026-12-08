// swift-tools-version:6.0
import PackageDescription

// ADR 0030 spike: the FaifoComputer agent app and its stdio MCP front.
let package = Package(
    name: "FaifoComputer",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "FaifoComputer", targets: ["FaifoComputer"]),
        .executable(name: "faifocomputer-mcp", targets: ["FaifoComputerMCP"]),
    ],
    targets: [
        .target(name: "ComputerProtocol"),
        .executableTarget(name: "FaifoComputer", dependencies: ["ComputerProtocol"]),
        .executableTarget(name: "FaifoComputerMCP", dependencies: ["ComputerProtocol"]),
        .testTarget(name: "ComputerProtocolTests", dependencies: ["ComputerProtocol"]),
    ],
    swiftLanguageModes: [.v5]
)
