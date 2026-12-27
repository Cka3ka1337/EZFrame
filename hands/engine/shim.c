// SPDX-License-Identifier: Unlicense
// Отвечает QNN, что умеет DSP. Переходник fastrpc в SteamOS запроса DSPRPC_GET_DSP_INFO не знает, а без ответа QNN не
// запускается. Подставляется через LD_PRELOAD.

enum { DSPRPC_GET_DSP_INFO = 2, UNKNOWN_CAPABILITY = 0xE };

struct capability
{
	unsigned domain, attribute, value;
};

int remote_handle_control(unsigned request, void *data, unsigned size)
{
	// По порядку remote_dsp_attributes: есть DSP, чужие процессы разрешены, HVX на 64 и на 128 байт, VTCM, ..., v66.
	static const unsigned values[] = {1, 1, 0, 4, 262144, 1, 0x66, 0, 0, 0};
	struct capability *c = data;
	(void)size;
	if (request != DSPRPC_GET_DSP_INFO) {
		return 0;
	}
	if (c->attribute >= sizeof(values) / sizeof(values[0])) {
		return UNKNOWN_CAPABILITY;
	}
	c->value = values[c->attribute];
	return 0;
}

int remote_handle_control_domain(int domain, unsigned handle, unsigned request, void *data, unsigned size)
{
	(void)domain;
	(void)handle;
	return remote_handle_control(request, data, size);
}
