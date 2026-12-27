# SPDX-License-Identifier: Unlicense
"""Перевод сетей рук из графа нейроблока HTA (.qhta) в TFLite uint8 с теми же весами.

У нейроблока HTA в ядре SteamOS нет драйвера, поэтому сети считает соседний DSP, а ему нужен TFLite. Видов операций в
этих графах всего пять: свёртка, поканальная свёртка, сложение и выборки наибольшего и среднего.
"""

import struct
from pathlib import Path
from typing import Any, NamedTuple

import flatbuffers
import numpy as np
from ai_edge_litert import schema_py_generated as tfl


class Tensor(NamedTuple):
    """Вход или выход сети."""

    shape: tuple[int, ...]
    zero: int
    scale: float


class Constant(NamedTuple):
    shape: tuple[int, ...]
    data: bytes

    def number(self) -> float:
        return struct.unpack("<f", self.data[:4])[0]


class Node(NamedTuple):
    number: int
    op: int
    padding: int
    inputs: list[tuple[int, int]]  # узел и номер его выхода
    shapes: list[tuple[int, ...]]  # выходы: высота, ширина, каналы


class Graph(NamedTuple):
    name: str
    inputs: list[Tensor]
    outputs: list[Tensor]
    constants: dict[int, Constant]
    nodes: list[Node]


class Value(NamedTuple):
    """Посчитанный тензор: номер в модели, размер, шаг и ноль."""

    tensor: int
    shape: tuple[int, ...]
    scale: float
    zero: int


def read(raw: bytes) -> Graph:
    """Разобрать .qhta (описание: native/hta_engine/qhta_format.h в PicoHandEnhance)."""
    header = struct.unpack_from("<2I64s8I", raw)
    inputs, outputs, constants, nodes, payload = header[3:8]
    at = struct.calcsize("<2I64s8I")

    def take(layout: str) -> tuple[Any, ...]:
        nonlocal at
        values = struct.unpack_from(layout, raw, at)
        at += struct.calcsize(layout)
        return values

    ends = []
    for _ in range(inputs + outputs):
        v = take("<4IIi3f2I")
        ends.append(Tensor(v[:4], v[5], v[6]))
    known = {}
    for _ in range(constants):
        number, *shape, offset, size = take("<7I")
        known[number] = Constant(tuple(shape), raw[payload + offset : payload + offset + size])
    steps = []
    for _ in range(nodes):
        number, op, padding, sources, results = take("<5I")
        took = [take("<2I") for _ in range(sources)]
        gave = [take("<6I")[2:5] for _ in range(results)]
        steps.append(Node(number, op, padding, took, gave))
    return Graph(header[2].split(b"\0")[0].decode(), ends[:inputs], ends[inputs:], known, steps)


def quantization(low: float, high: float) -> tuple[float, int]:
    """Шаг и ноль для uint8: диапазон обязан содержать ноль, и ноль попадает в целое."""
    low, high = min(low, 0.0), max(high, 0.0)
    step = (high - low) / 255 if high > low else 1.0
    return step, int(np.clip(round(-low / step), 0, 255))


class Model:
    """Собирает файл TFLite."""

    def __init__(self) -> None:
        self.tensors: list[Any] = []
        self.operators: list[Any] = []
        self.codes: list[int] = []
        self.buffers = [b""]  # нулевой буфер по правилам формата пустой

    def tensor(
        self,
        name: str,
        shape: tuple[int, ...],
        kind: int,
        scale: float | None = None,
        zero: int = 0,
        data: np.ndarray | None = None,
    ) -> int:
        t = tfl.TensorT()
        t.name, t.shape, t.type, t.buffer = name.encode(), [int(n) for n in shape], kind, 0
        if data is not None:
            self.buffers.append(np.ascontiguousarray(data).tobytes())
            t.buffer = len(self.buffers) - 1
        if scale is not None:
            t.quantization = tfl.QuantizationParametersT()
            t.quantization.scale, t.quantization.zeroPoint = [float(scale)], [int(zero)]
        self.tensors.append(t)
        return len(self.tensors) - 1

    def operator(self, code: int, inputs: list[int], output: int, options_type: int, options: Any) -> None:
        if code not in self.codes:
            self.codes.append(code)
        o = tfl.OperatorT()
        o.opcodeIndex, o.inputs, o.outputs = self.codes.index(code), inputs, [output]
        o.builtinOptionsType, o.builtinOptions = options_type, options
        self.operators.append(o)

    def save(self, target: Path, inputs: list[int], outputs: list[int]) -> None:
        graph = tfl.SubGraphT()
        graph.tensors, graph.operators, graph.name = self.tensors, self.operators, b"main"
        graph.inputs, graph.outputs = inputs, outputs
        model = tfl.ModelT()
        model.version, model.subgraphs, model.description = 3, [graph], b"hands"
        model.operatorCodes, model.buffers = [], []
        for code in self.codes:
            c = tfl.OperatorCodeT()
            c.builtinCode, c.deprecatedBuiltinCode, c.version = code, min(code, 127), 1
            model.operatorCodes.append(c)
        for data in self.buffers:
            b = tfl.BufferT()
            b.data = np.frombuffer(data, np.uint8) if data else None
            model.buffers.append(b)
        builder = flatbuffers.Builder(1 << 20)
        builder.Finish(model.Pack(builder), b"TFL3")
        target.write_bytes(builder.Output())


def convert(graph: Graph, ops: dict[int, str], target: Path) -> None:
    """Записать граф как TFLite. ops: имена операций по их номерам в этом файле."""
    model = Model()
    batch = graph.inputs[0].shape[0]
    values: dict[tuple[int, int], Value] = {}
    first: list[int] = []
    last: list[int] = []

    def padded(node: Node, source: Value, window: tuple[int, int], step: tuple[int, int]) -> tuple[Value, int]:
        """Поля вокруг картинки: какой способ TFLite даёт то же самое, при нужде с отдельной операцией PAD."""
        if node.padding == 2 or window == (1, 1):
            return source, tfl.Padding.VALID
        need = [
            max(0, (-(-size // by) - 1) * by + wide - size)
            for size, wide, by in zip(source.shape[1:3], window, step, strict=True)
        ]
        if node.padding == 1 or need == [window[0] - 1, window[1] - 1]:
            return source, tfl.Padding.SAME
        # «Как в Caffe»: поровну с двух сторон. С SAME совпадает, только если та сама вышла симметричной.
        high, wide = (window[0] - 1) // 2, (window[1] - 1) // 2
        shape = (source.shape[0], source.shape[1] + 2 * high, source.shape[2] + 2 * wide, source.shape[3])
        sides = np.array([[0, 0], [high, high], [wide, wide], [0, 0]], "<i4")
        fields = model.tensor(f"p{node.number}", (4, 2), tfl.TensorType.INT32, data=sides)
        bigger = model.tensor(f"pad{node.number}", shape, tfl.TensorType.UINT8, source.scale, source.zero)
        options = tfl.PadOptionsT()
        model.operator(tfl.BuiltinOperator.PAD, [source.tensor, fields], bigger, tfl.BuiltinOptions.PadOptions, options)
        return Value(bigger, shape, source.scale, source.zero), tfl.Padding.VALID

    for node in graph.nodes:
        op = ops[node.op]
        if op.endswith("INPUT"):
            for i, end in enumerate(graph.inputs):
                shape = (batch, *end.shape[1:])
                tensor = model.tensor(f"in{i}", shape, tfl.TensorType.UINT8, end.scale, end.zero)
                values[node.number, i] = Value(tensor, shape, end.scale, end.zero)
                first.append(tensor)
            continue
        if op.endswith("OUTPUT"):
            last = [values[source].tensor for source in node.inputs]
            continue

        source = values[node.inputs[0]]
        shape = (batch, *node.shapes[0])

        def given(i: int, node: Node = node) -> Constant:
            return graph.constants[node.inputs[i][0]]

        def limits(i: int) -> tuple[float, float]:
            return given(i).number(), given(i + 1).number()

        def result(scale: float, zero: int, node: Node = node, shape: tuple[int, ...] = shape) -> Value:
            return Value(model.tensor(f"t{node.number}", shape, tfl.TensorType.UINT8, scale, zero), shape, scale, zero)

        if "upernode" in op:  # свёртка вместе со сдвигом и округлением
            by_channel = "Depthwise" in op
            window, step = given(1).shape, given(6).shape[1:3]
            weights = np.frombuffer(given(1).data, np.uint8)[: int(np.prod(window))].reshape(window)
            weight_scale, weight_zero = quantization(*limits(4))
            low, high = limits(8)
            count = given(7).shape[3]
            shift = np.frombuffer(given(7).data, "<i4")[:count].astype("f8") * (max(-low, high) / 2**31)
            shift = np.clip(np.round(shift / (source.scale * weight_scale)), -(2**31), 2**31 - 1).astype("<i4")
            source, padding = padded(node, source, window[:2], step)
            if by_channel:
                weights = weights.reshape(1, window[0], window[1], window[2] * window[3])
                options = tfl.DepthwiseConv2DOptionsT()
                options.depthMultiplier = int(window[3])
                code, options_type = tfl.BuiltinOperator.DEPTHWISE_CONV_2D, tfl.BuiltinOptions.DepthwiseConv2DOptions
            else:
                weights = weights.transpose(3, 0, 1, 2)
                options = tfl.Conv2DOptionsT()
                code, options_type = tfl.BuiltinOperator.CONV_2D, tfl.BuiltinOptions.Conv2DOptions
            inputs = [
                source.tensor,
                model.tensor(
                    f"w{node.number}", weights.shape, tfl.TensorType.UINT8, weight_scale, weight_zero, weights
                ),
                model.tensor(f"b{node.number}", (count,), tfl.TensorType.INT32, source.scale * weight_scale, 0, shift),
            ]
            value = result(*quantization(*limits(10)))
            options.dilationHFactor = options.dilationWFactor = 1
        elif "QuantizedAdd" in op:
            inputs = [source.tensor, values[node.inputs[1]].tensor]
            value = result(*quantization(*limits(6)))
            options = tfl.AddOptionsT()
            code, options_type = tfl.BuiltinOperator.ADD, tfl.BuiltinOptions.AddOptions
        elif "Pool" in op:
            window, step = given(3).shape[1:3], given(4).shape[1:3]
            scale, zero = source.scale, source.zero
            source, padding = padded(node, source, window, step)
            inputs = [source.tensor]
            value = result(scale, zero)
            options = tfl.Pool2DOptionsT()
            options.filterHeight, options.filterWidth = (int(n) for n in window)
            code = tfl.BuiltinOperator.MAX_POOL_2D if "Max" in op else tfl.BuiltinOperator.AVERAGE_POOL_2D
            options_type = tfl.BuiltinOptions.Pool2DOptions
        else:
            raise ValueError(f"нет перевода для операции {op}")

        if "QuantizedAdd" not in op:
            options.padding = padding
            options.strideH, options.strideW = (int(n) for n in step)
        options.fusedActivationFunction = 0
        model.operator(code, inputs, value.tensor, options_type, options)
        values[node.number, 0] = value

    model.save(target, first, last)
