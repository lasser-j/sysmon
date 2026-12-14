# ADR-0007: gRPC as Primary Transport

**Status:** Accepted
**Date:** 2026-12

## Context

The system monitor needs to expose collected metrics to external consumers: a Qt Widgets UI (see [ADR-0005](ADR-0005-qt-widgets-ui.md)) and potentially remote dashboards or other tooling. Two candidates were evaluated:

**Option A - REST (HTTP/JSON)**
Simple, browser-native, wide tooling support. Live metrics require polling or Server-Sent Events.

**Option B - gRPC (HTTP/2 + Protobuf)**
Binary protocol, schema-first via `.proto` files, native bidirectional and server streaming.

## Decision

**gRPC as the primary transport.** An optional thin REST adapter may be added after the vertical slice for browser-based inspection or third-party integration.

## Rationale

**Streaming:** `StreamMetrics` as a server-streaming RPC is the natural model for live metric delivery. The Qt UI subscribes once and receives a continuous stream of `MetricEvent` messages. Polling-based REST would require either short intervals (high overhead) or SSE (no ready-made client in Qt).

**Schema as documentation:** The `.proto` file in `transport/proto/` is the authoritative API contract. It is version-controlled, human-readable, and generates both server and client stubs - making the API design explicit to any reviewer without reading implementation code.

**Tooling and ecosystem:** gRPC is widely used for service and telemetry APIs. The same `.proto` file generates code for many languages, so a later client in another language (for example a Python script or a web gateway) needs no hand-written parsing, and tools such as `grpcurl` can inspect the service.

**Performance on embedded targets:** Protobuf serialisation is significantly more compact than JSON, which matters for constrained network links. gRPC overhead is expected to be negligible on aarch64, which is deferred until after the vertical slice.

## Transport Layout

```
transport/
└── proto/
    └── sysmon.proto     # MonitoringService RPC definitions

apps/sysmon-daemon/
└── ...                  # MonitoringServiceImpl, reads the MetricStore

apps/sysmon-ui/
└── ...                  # MetricStreamClient, Qt-free gRPC client
```

`transport` holds only the contract, which is the proto file and the generated code. The server implementation lives in `apps/sysmon-daemon` next to the `MetricStore` that it reads (the daemon's holder of the latest metric snapshot, see [architecture](../architecture.md)), and the client lives in `apps/sysmon-ui` as a separate CMake library without Qt. Both apps link `transport`, and `transport` depends on no app. A server inside `transport` would need either an interface to the store or a dependency on the daemon, and the dependency direction forbids the latter. The client is consumer logic (callback, cancel, later reconnect), so it belongs to the consumer as well.

## Consequences

- Requires `grpc++` and `protobuf` as build dependencies. Both come from vcpkg in manifest mode (see [ADR-0006](ADR-0006-dependency-management.md)) and are found via `find_package(gRPC CONFIG REQUIRED)`. For the aarch64 image, which is deferred, the Yocto layer will have to provide them.
- Proto codegen is integrated into the CMake build via `protobuf_generate` and the gRPC plugin - no manual codegen step required.
- The UI client wraps the generated gRPC C++ client stubs. No intermediate HTTP layer is needed.
- A REST adapter can be added later next to the gRPC server in the daemon, without touching the service logic. It maps HTTP requests to the same `MetricStore` reads.
