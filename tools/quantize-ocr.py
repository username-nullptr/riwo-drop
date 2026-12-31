"""Build local PP-OCRv5 variants. Only runs on the build host."""
import argparse
from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper


def pack(source, dest, mode):
    model = onnx.load(source)
    graph = model.graph
    if source.resolve() == dest.resolve():
        raise ValueError("Refusing to replace the original model")
    if model.opset_import[0].version < 13:
        raise ValueError("Per-axis quantization requires opset 13 or higher")

    # Only pack constant convolution kernels and dense projections. Preserve
    # small kernels, biases, activation tensors and the embedded alphabet.
    weights = {node.input[1]: node.op_type for node in graph.node
               if node.op_type in ("Conv", "MatMul")}
    initializers, unpack, dynamic = [], [], {}
    for tensor in graph.initializer:
        name = tensor.name
        op = weights.get(name)
        if not op or tensor.data_type != TensorProto.FLOAT or len(tensor.raw_data) < 1024:
            initializers.append(tensor)
            continue
        values = numpy_helper.to_array(tensor)
        if mode == "fp16" or (mode == "mixed" and op == "Conv"):
            initializers.append(numpy_helper.from_array(values.astype(np.float16), name + ".fp16"))
            unpack.append(helper.make_node("Cast", [name + ".fp16"], [name], to=TensorProto.FLOAT))
            continue

        axis = 0 if op == "Conv" else 1
        reduce_axes = tuple(i for i in range(values.ndim) if i != axis)
        scale = np.max(np.abs(values), axis=reduce_axes, keepdims=True) / np.float32(127)
        scale[scale == 0] = 1
        quantized = np.rint(values / scale).clip(-127, 127).astype(np.int8)
        if mode in ("packed", "mixed"):
            # Express the symmetric scale as a constant expression. The CPU
            # runtime can fold it before inference and prepack the kernels.
            initializers.extend([numpy_helper.from_array(quantized, name + ".int8"),
                                 numpy_helper.from_array(scale, name + ".scale")])
            unpack.append(helper.make_node("Cast", [name + ".int8"], [name + ".float"], to=TensorProto.FLOAT))
            unpack.append(helper.make_node("Mul", [name + ".float", name + ".scale"], [name]))
            continue
        inputs = [name + suffix for suffix in (".int8", ".scale", ".zero")]
        scale = scale.flatten()
        zero = np.zeros_like(scale, dtype=np.int8)
        for data, key in zip((quantized, scale, zero), inputs):
            initializers.append(numpy_helper.from_array(data, key))
        if op == "MatMul" and mode == "dynamic":
            dynamic[name] = inputs
        else:
            unpack.append(helper.make_node("DequantizeLinear", inputs, [name], axis=axis))

    nodes = list(unpack)
    for node in graph.node:
        if node.op_type != "MatMul" or node.input[1] not in dynamic:
            nodes.append(node)
            continue
        # This variant also quantizes activations for the constant-weight
        # projections. Attention products of two variable inputs stay float.
        weight, scale, zero = dynamic[node.input[1]]
        out = node.output[0]
        q, s, z = (out + suffix for suffix in (".q", ".s", ".z"))
        nodes.extend([
            helper.make_node("DynamicQuantizeLinear", [node.input[0]], [q, s, z]),
            helper.make_node("MatMulInteger", [q, weight, z, zero], [out + ".acc"]),
            helper.make_node("Cast", [out + ".acc"], [out + ".float"], to=TensorProto.FLOAT),
            helper.make_node("Mul", [s, scale], [out + ".scale"]),
            helper.make_node("Mul", [out + ".float", out + ".scale"], [out]),
        ])

    del graph.initializer[:]
    graph.initializer.extend(initializers)
    del graph.node[:]
    graph.node.extend(nodes)
    onnx.checker.check_model(model)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(model.SerializeToString(deterministic=True))
    print(f"{dest.name}: {source.stat().st_size} -> {dest.stat().st_size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["int8", "fp16", "dynamic", "packed", "mixed"])
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    pack(args.source, args.destination, args.mode)
