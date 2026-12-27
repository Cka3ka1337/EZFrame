// SPDX-License-Identifier: MIT
// Замена hta_engine.cpp из PicoHandEnhance: тот же класс HtaEngine, но сеть считает DSP через TFLite и QNN.
//
// У нейроблока HTA в ядре SteamOS нет драйвера. Рядом с каждой сетью X.qhta (отсюда берутся размеры входов и выходов)
// лежит переведённая X.tflite (nets/make.py). Папку с библиотеками QNN задаёт переменная QNN_DIR.
#include "hta_engine.h"
#include "tensorflow/lite/c/c_api.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <map>

namespace {

struct Net
{
	TfLiteModel *model = nullptr;
	TfLiteInterpreterOptions *options = nullptr;
	TfLiteInterpreter *interpreter = nullptr;
};

std::map<const HtaEngine *, Net> nets; // в самом классе места под TFLite нет

void close(const Net &net)
{
	if (net.interpreter != nullptr) {
		TfLiteInterpreterDelete(net.interpreter);
	}
	if (net.options != nullptr) {
		TfLiteInterpreterOptionsDelete(net.options);
	}
	if (net.model != nullptr) {
		TfLiteModelDelete(net.model);
	}
}

bool fail(std::string *error, const std::string &what)
{
	if (error != nullptr) {
		*error = what;
	}
	return false;
}

//! Счёт на DSP, один на все сети: DSP даёт процессу один сеанс.
TfLiteDelegate *dsp()
{
	static TfLiteDelegate *delegate = []() -> TfLiteDelegate * {
		using Report = void (*)(const char *);
		using Create = TfLiteDelegate *(*)(const char *const *, const char *const *, size_t, Report);
		const char *folder = getenv("QNN_DIR");
		const std::string qnn = folder != nullptr ? folder : "", backend = qnn + "/libQnnDsp.so";
		void *library = dlopen((qnn + "/libQnnTFLiteDelegate.so").c_str(), RTLD_NOW);
		if (library == nullptr) {
			fprintf(stderr, "QNN: %s\n", dlerror());
			return nullptr;
		}
		const auto create = reinterpret_cast<Create>(dlsym(library, "tflite_plugin_create_delegate"));
		if (create == nullptr) {
			return nullptr;
		}
		const char *keys[] = {"backend_type", "library_path", "skel_library_dir"};
		const char *values[] = {"dsp", backend.c_str(), qnn.c_str()};
		return create(keys, values, 3, [](const char *what) { fprintf(stderr, "QNN: %s\n", what); });
	}();
	return delegate;
}

} // namespace

bool HtaEngine::checked_tensor_byte_size(const QhtaIoTensorDesc &desc, uint32_t batch, uint32_t &bytes)
{
	uint64_t size = batch != 0 ? batch : desc.shape[0];
	for (const uint64_t by : {desc.shape[1], desc.shape[2], desc.shape[3], desc.elem_size}) {
		size *= by;
	}
	if (size == 0 || size > INT32_MAX) {
		return false;
	}
	bytes = uint32_t(size);
	return true;
}

uint32_t HtaEngine::tensor_byte_size(const QhtaIoTensorDesc &desc, uint32_t batch)
{
	uint32_t bytes = 0;
	return checked_tensor_byte_size(desc, batch, bytes) ? bytes : 0;
}

bool HtaEngine::load(const std::string &path, const HtaRuntimeConfig &, HtaLoadStats *, std::string *error)
{
	teardown();
	FILE *file = fopen(path.c_str(), "rb");
	if (file == nullptr) {
		return fail(error, "нет файла " + path);
	}
	QhtaHeader header{};
	bool good = fread(&header, sizeof(header), 1, file) == 1 && header.magic == QHTA_MAGIC &&
				header.version == QHTA_VERSION && header.num_inputs < 9 && header.num_outputs < 9;
	if (good) {
		input_descs_.resize(header.num_inputs);
		output_descs_.resize(header.num_outputs);
		good = fread(input_descs_.data(), sizeof(QhtaIoTensorDesc), header.num_inputs, file) == header.num_inputs &&
			   fread(output_descs_.data(), sizeof(QhtaIoTensorDesc), header.num_outputs, file) == header.num_outputs;
	}
	fclose(file);
	if (!good) {
		return fail(error, "повреждён " + path);
	}
	header.name[sizeof(header.name) - 1] = 0;
	model_name_ = header.name;

	const std::string net_path = path.substr(0, path.rfind('.')) + ".tflite";
	TfLiteDelegate *delegate = dsp();
	if (delegate == nullptr) {
		return fail(error, "не запустилась среда QNN");
	}
	Net &net = nets[this];
	net.model = TfLiteModelCreateFromFile(net_path.c_str());
	if (net.model == nullptr) {
		teardown();
		return fail(error, "не открылась " + net_path);
	}
	net.options = TfLiteInterpreterOptionsCreate();
	TfLiteInterpreterOptionsAddDelegate(net.options, delegate);
	net.interpreter = TfLiteInterpreterCreate(net.model, net.options);
	if (net.interpreter == nullptr || TfLiteInterpreterAllocateTensors(net.interpreter) != kTfLiteOk) {
		teardown();
		return fail(error, "сеть не собралась: " + net_path);
	}
	if (TfLiteInterpreterGetInputTensorCount(net.interpreter) != int(num_inputs()) ||
		TfLiteInterpreterGetOutputTensorCount(net.interpreter) != int(num_outputs())) {
		teardown();
		return fail(error, "входы и выходы не те: " + net_path);
	}
	ready_ = true;
	return true;
}

bool HtaEngine::execute(const std::vector<const uint8_t *> &inputs, const std::vector<uint32_t> &input_bytes,
						std::vector<std::vector<uint8_t>> &outputs, uint32_t batch, std::string *error) const
{
	const auto found = nets.find(this);
	if (!ready_ || found == nets.end() || batch != 0 || inputs.size() != num_inputs()) {
		return fail(error, "сеть не готова");
	}
	TfLiteInterpreter *interpreter = found->second.interpreter;
	for (size_t k = 0; k < inputs.size(); k++) {
		TfLiteTensor *tensor = TfLiteInterpreterGetInputTensor(interpreter, int(k));
		if (TfLiteTensorCopyFromBuffer(tensor, inputs[k], input_bytes[k]) != kTfLiteOk) {
			return fail(error, "не тот размер входа");
		}
	}
	if (TfLiteInterpreterInvoke(interpreter) != kTfLiteOk) {
		return fail(error, "счёт на DSP не удался");
	}
	outputs.resize(num_outputs());
	for (size_t k = 0; k < outputs.size(); k++) {
		const TfLiteTensor *tensor = TfLiteInterpreterGetOutputTensor(interpreter, int(k));
		const uint32_t bytes = tensor_byte_size(output_descs_[k]);
		if (TfLiteTensorByteSize(tensor) != bytes) {
			return fail(error, "не тот размер выхода");
		}
		outputs[k].resize(bytes);
		memcpy(outputs[k].data(), TfLiteTensorData(tensor), bytes);
	}
	return true;
}

void HtaEngine::teardown()
{
	ready_ = false;
	const auto found = nets.find(this);
	if (found != nets.end()) {
		close(found->second);
		nets.erase(found);
	}
}

HtaEngine::~HtaEngine()
{
	teardown();
}
