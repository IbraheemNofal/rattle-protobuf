// Generates Rust types for proto/bench.proto with prost-build. Requires protoc:
// run_bench.sh sets PROTOC to the protoc built from the pinned protobuf release.
fn main() {
    println!("cargo:rerun-if-changed=../proto/bench.proto");
    prost_build::compile_protos(&["../proto/bench.proto"], &["../proto"]).unwrap();
}
