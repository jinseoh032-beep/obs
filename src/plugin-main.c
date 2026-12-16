/*
 * Jangsan Church Broadcast - OBS Audio Master
 * GNU General Public License v2 or later
 */

#include <obs-module.h>
#include <plugin-support.h>
#include <math.h>

#define PI_F 3.14159265358979323846f

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "ko-KR")

struct biquad {
	float b0, b1, b2, a1, a2;
	float z1, z2;
};

struct church_filter {
	bool enabled;
	bool noise_enabled;
	float noise_reduction_db;
	float noise_floor_db;
	float noise_threshold_db;
	float noise_attack_ms;
	float noise_release_ms;
	float noise_envelope;

	bool clarity_enabled;
	float clarity_amount;
	float deess_amount;
	float low_cut_hz;
	float presence_hz;
	float air_hz;

	bool agc_enabled;
	float target_db;
	float agc_attack_ms;
	float agc_release_ms;
	float agc_hold_ms;
	float agc_max_gain_db;
	float agc_min_gain_db;
	float agc_gain_db;
	float agc_envelope_db;
	float limiter_threshold_db;
	float rms_accum;
	uint32_t rms_frames;
	uint32_t rms_interval;
	uint32_t agc_hold_frames;

	struct biquad hp[8];
	struct biquad lp[8];
	struct biquad presence[8];
	struct biquad air[8];
	float deess_z[8];
};

static float db_to_gain(float db)
{
	return powf(10.0f, db / 20.0f);
}

static float gain_to_db(float gain)
{
	return 20.0f * log10f(fmaxf(gain, 1e-7f));
}

static float coefficient(float ms, float sample_rate)
{
	float seconds = ms / 1000.0f;
	return seconds <= 0.0f ? 0.0f
			       : expf(-1.0f / (seconds * sample_rate));
}

static void biquad_reset(struct biquad *b)
{
	b->z1 = 0.0f;
	b->z2 = 0.0f;
}

static float biquad_process(struct biquad *b, float input)
{
	float output =
		b->b0 * input + b->z1;
	b->z1 = b->b1 * input - b->a1 * output + b->z2;
	b->z2 = b->b2 * input - b->a2 * output;
	return output;
}

static void biquad_lowpass(struct biquad *b, float hz, float q,
			   float sample_rate)
{
	float w = 2.0f * PI_F * hz / sample_rate;
	float cw = cosf(w);
	float sw = sinf(w);
	float alpha = sw / (2.0f * q);
	float a0 = 1.0f + alpha;
	b->b0 = ((1.0f - cw) / 2.0f) / a0;
	b->b1 = (1.0f - cw) / a0;
	b->b2 = b->b0;
	b->a1 = (-2.0f * cw) / a0;
	b->a2 = (1.0f - alpha) / a0;
}

static void biquad_highpass(struct biquad *b, float hz, float q,
			    float sample_rate)
{
	float w = 2.0f * PI_F * hz / sample_rate;
	float cw = cosf(w);
	float sw = sinf(w);
	float alpha = sw / (2.0f * q);
	float a0 = 1.0f + alpha;
	b->b0 = ((1.0f + cw) / 2.0f) / a0;
	b->b1 = -(1.0f + cw) / a0;
	b->b2 = b->b0;
	b->a1 = (-2.0f * cw) / a0;
	b->a2 = (1.0f - alpha) / a0;
}

static void biquad_peaking(struct biquad *b, float hz, float gain_db,
			   float q, float sample_rate)
{
	float w = 2.0f * PI_F * hz / sample_rate;
	float cw = cosf(w);
	float sw = sinf(w);
	float alpha = sw / (2.0f * q);
	float a = powf(10.0f, gain_db / 40.0f);
	float a0 = 1.0f + alpha / a;
	b->b0 = (1.0f + alpha * a) / a0;
	b->b1 = (-2.0f * cw) / a0;
	b->b2 = (1.0f - alpha * a) / a0;
	b->a1 = (-2.0f * cw) / a0;
	b->a2 = (1.0f - alpha / a) / a0;
}

static const char *church_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Church Broadcast Master";
}

static void *church_create(obs_data_t *settings, obs_source_t *source)
{
	struct church_filter *filter = bzalloc(sizeof(*filter));
	UNUSED_PARAMETER(source);
	obs_source_update(source, settings);
	for (uint32_t i = 0; i < 8; i++)
		filter->deess_z[i] = 0.0f;
	return filter;
}

static void church_destroy(void *data)
{
	bfree(data);
}

static void church_update(void *data, obs_data_t *settings)
{
	struct church_filter *filter = data;
	float sample_rate =
		(float)audio_output_get_sample_rate(obs_get_audio());

	filter->enabled = obs_data_get_bool(settings, "enabled");
	filter->noise_enabled =
		obs_data_get_bool(settings, "noise_enabled");
	filter->noise_reduction_db =
		(float)obs_data_get_double(settings, "noise_reduction_db");
	filter->noise_threshold_db =
		(float)obs_data_get_double(settings, "noise_threshold_db");
	filter->noise_attack_ms =
		(float)obs_data_get_double(settings, "noise_attack_ms");
	filter->noise_release_ms =
		(float)obs_data_get_double(settings, "noise_release_ms");

	filter->clarity_enabled =
		obs_data_get_bool(settings, "clarity_enabled");
	filter->clarity_amount =
		(float)obs_data_get_double(settings, "clarity_amount");
	filter->deess_amount =
		(float)obs_data_get_double(settings, "deess_amount");
	filter->low_cut_hz =
		(float)obs_data_get_double(settings, "low_cut_hz");
	filter->presence_hz =
		(float)obs_data_get_double(settings, "presence_hz");
	filter->air_hz =
		(float)obs_data_get_double(settings, "air_hz");

	filter->agc_enabled =
		obs_data_get_bool(settings, "agc_enabled");
	filter->target_db =
		(float)obs_data_get_double(settings, "target_db");
	filter->agc_attack_ms =
		(float)obs_data_get_double(settings, "agc_attack_ms");
	filter->agc_release_ms =
		(float)obs_data_get_double(settings, "agc_release_ms");
	filter->agc_hold_ms =
		(float)obs_data_get_double(settings, "agc_hold_ms");
	filter->agc_max_gain_db =
		(float)obs_data_get_double(settings, "agc_max_gain_db");
	filter->agc_min_gain_db =
		(float)obs_data_get_double(settings, "agc_min_gain_db");
	filter->limiter_threshold_db =
		(float)obs_data_get_double(settings, "limiter_threshold_db");

	filter->rms_interval =
		sample_rate > 0.0f ? (uint32_t)(sample_rate * 0.020f) : 960;

	uint32_t channels =
		(uint32_t)audio_output_get_channels(obs_get_audio());
	if (channels > 8)
		channels = 8;

	for (uint32_t ch = 0; ch < channels; ch++) {
		biquad_reset(&filter->hp[ch]);
		biquad_reset(&filter->lp[ch]);
		biquad_reset(&filter->presence[ch]);
		biquad_reset(&filter->air[ch]);
		if (sample_rate > 0.0f) {
			biquad_highpass(&filter->hp[ch], filter->low_cut_hz,
					0.707f, sample_rate);
			biquad_lowpass(&filter->lp[ch], 15000.0f,
				       0.707f, sample_rate);
			biquad_peaking(&filter->presence[ch],
				       filter->presence_hz,
				       filter->clarity_amount, 0.9f,
				       sample_rate);
			biquad_peaking(&filter->air[ch], filter->air_hz,
				       filter->clarity_amount * 0.55f,
				       0.8f, sample_rate);
		}
	}
}

static struct obs_audio_data *church_filter_audio(void *data,
						  struct obs_audio_data *audio)
{
	struct church_filter *filter = data;
	if (!filter->enabled || !audio)
		return audio;

	float sample_rate =
		(float)audio_output_get_sample_rate(obs_get_audio());
	if (sample_rate <= 0.0f)
		return audio;

	uint32_t channels =
		(uint32_t)audio_output_get_channels(obs_get_audio());
	if (channels > 8)
		channels = 8;
	uint32_t frames = (uint32_t)audio->frames;

	float noise_attack =
		coefficient(filter->noise_attack_ms, sample_rate);
	float noise_release =
		coefficient(filter->noise_release_ms, sample_rate);
	float agc_attack =
		coefficient(filter->agc_attack_ms, sample_rate);
	float agc_release =
		coefficient(filter->agc_release_ms, sample_rate);

	for (uint32_t i = 0; i < frames; i++) {
		float block_peak = 0.0f;

		for (uint32_t ch = 0; ch < channels; ch++) {
			float *samples = (float *)audio->data[ch];
			if (!samples)
				continue;

			float sample = samples[i];

			if (filter->noise_enabled) {
				sample = biquad_process(&filter->hp[ch], sample);
				sample = biquad_process(&filter->lp[ch], sample);

				float level_db =
					gain_to_db(fabsf(sample));
				float threshold =
					filter->noise_threshold_db;
				bool is_voice =
					level_db >= threshold;
				float target =
					is_voice ? 1.0f : db_to_gain(
							       -filter->noise_reduction_db);
				float coeff =
					is_voice ? noise_attack : noise_release;
				filter->noise_envelope =
					coeff * filter->noise_envelope +
					(1.0f - coeff) * target;

				sample *= filter->noise_envelope;
			}

			if (filter->clarity_enabled) {
				sample = biquad_process(
					&filter->presence[ch], sample);
				sample = biquad_process(
					&filter->air[ch], sample);

				float deess_limit =
					db_to_gain(-42.0f + filter->deess_amount);
				float hf = sample - filter->deess_z[ch];
				filter->deess_z[ch] =
					filter->deess_z[ch] * 0.93f + sample * 0.07f;
				if (fabsf(hf) > deess_limit)
					sample -= hf * filter->deess_amount * 0.006f;
			}

			if (filter->agc_enabled) {
				filter->rms_accum += sample * sample;
				filter->rms_frames++;

				if (filter->rms_frames >= filter->rms_interval) {
					float rms =
						sqrtf(filter->rms_accum /
						      (float)filter->rms_frames);
					float rms_db =
						gain_to_db(rms);
					float desired_db =
						filter->target_db - rms_db;

					desired_db = fminf(desired_db,
							   filter->agc_max_gain_db);
					desired_db = fmaxf(desired_db,
							   filter->agc_min_gain_db);

					bool raising =
						desired_db > filter->agc_envelope_db;
					float coeff =
						raising ? agc_attack : agc_release;
					filter->agc_envelope_db =
						coeff * filter->agc_envelope_db +
						(1.0f - coeff) * desired_db;

					filter->agc_gain_db =
						filter->agc_envelope_db;
					filter->rms_accum = 0.0f;
					filter->rms_frames = 0;
				}

				sample *= db_to_gain(filter->agc_gain_db);
			}

			float limiter =
				db_to_gain(filter->limiter_threshold_db);
			if (fabsf(sample) > limiter) {
				float excess =
					limiter / fmaxf(fabsf(sample), limiter);
				sample *= excess;
			}

			sample = fmaxf(fminf(sample, 1.0f), -1.0f);
			samples[i] = sample;
			block_peak = fmaxf(block_peak, fabsf(sample));
		}
	}

	return audio;
}

static obs_properties_t *church_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_bool(props, "enabled", "전체 필터 사용");

	obs_properties_t *noise =
		obs_properties_create();
	obs_properties_add_bool(props, "noise_enabled", "1. 노이즈 억제");
	obs_properties_add_float_slider(props, "noise_reduction_db",
					"잡음 감소량 (dB)", 0.0, 18.0, 1.0);
	obs_properties_add_float_slider(props, "noise_threshold_db",
					"성도 목소리 기준 (dB)", -70.0, -20.0, 1.0);
	obs_properties_add_float_slider(props, "noise_attack_ms",
					"소리 시작 반응 (ms)", 1.0, 100.0, 1.0);
	obs_properties_add_float_slider(props, "noise_release_ms",
					"잡음 닫힘 반응 (ms)", 20.0, 1000.0, 10.0);
	obs_properties_destroy(noise);

	obs_properties_add_bool(props, "clarity_enabled", "2. 선명도 향상");
	obs_properties_add_float_slider(props, "clarity_amount",
					"선명도 (dB)", 0.0, 6.0, 0.5);
	obs_properties_add_float_slider(props, "deess_amount",
					"시비어트 제어", 0.0, 10.0, 0.5);
	obs_properties_add_float_slider(props, "low_cut_hz",
					"저음 차단 (Hz)", 50.0, 180.0, 5.0);
	obs_properties_add_float_slider(props, "presence_hz",
					"또렷함 주파수 (Hz)", 1500.0, 5000.0, 100.0);
	obs_properties_add_float_slider(props, "air_hz",
					"고음 선명 주파수 (Hz)", 6000.0, 12000.0, 100.0);

	obs_properties_add_bool(props, "agc_enabled", "3. 소리 자동 키우기");
	obs_properties_add_float_slider(props, "target_db",
					"목표 음량 (-18 권장)", -24.0, -12.0, 0.5);
	obs_properties_add_float_slider(props, "agc_attack_ms",
					"작은 소리 올림 반응 (ms)", 20.0, 500.0, 10.0);
	obs_properties_add_float_slider(props, "agc_release_ms",
					"큰 소리 자동 감소 (ms)", 100.0, 3000.0, 50.0);
	obs_properties_add_float_slider(props, "agc_hold_ms",
					"유지 시간 (ms)", 0.0, 500.0, 10.0);
	obs_properties_add_float_slider(props, "agc_max_gain_db",
					"최대 자동 게인 (dB)", 0.0, 18.0, 1.0);
	obs_properties_add_float_slider(props, "agc_min_gain_db",
					"최대 감속 게인 (dB)", -18.0, 0.0, 1.0);
	obs_properties_add_float_slider(props, "limiter_threshold_db",
					"최종 음량 제한 (dBFS)", -6.0, -1.0, 0.5);
	return props;
}

static void church_defaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, "enabled", true);

	obs_data_set_default_bool(settings, "noise_enabled", true);
	obs_data_set_default_double(settings, "noise_reduction_db", 12.0);
	obs_data_set_default_double(settings, "noise_threshold_db", -48.0);
	obs_data_set_default_double(settings, "noise_attack_ms", 12.0);
	obs_data_set_default_double(settings, "noise_release_ms", 180.0);

	obs_data_set_default_bool(settings, "clarity_enabled", true);
	obs_data_set_default_double(settings, "clarity_amount", 3.5);
	obs_data_set_default_double(settings, "deess_amount", 5.0);
	obs_data_set_default_double(settings, "low_cut_hz", 75.0);
	obs_data_set_default_double(settings, "presence_hz", 2800.0);
	obs_data_set_default_double(settings, "air_hz", 9000.0);

	obs_data_set_default_bool(settings, "agc_enabled", true);
	obs_data_set_default_double(settings, "target_db", -18.0);
	obs_data_set_default_double(settings, "agc_attack_ms", 120.0);
	obs_data_set_default_double(settings, "agc_release_ms", 900.0);
	obs_data_set_default_double(settings, "agc_hold_ms", 80.0);
	obs_data_set_default_double(settings, "agc_max_gain_db", 18.0);
	obs_data_set_default_double(settings, "agc_min_gain_db", -12.0);
	obs_data_set_default_double(settings, "limiter_threshold_db", -1.0);
}

struct obs_source_info church_filter_info = {
	.id = "church_broadcast_master",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = church_get_name,
	.create = church_create,
	.destroy = church_destroy,
	.get_properties = church_properties,
	.get_defaults = church_defaults,
	.update = church_update,
	.filter_audio = church_filter_audio,
};

bool obs_module_load(void)
{
	obs_register_source(&church_filter_info);
	obs_log(LOG_INFO,
		"Church Broadcast Master loaded (version %s)",
		PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_log(LOG_INFO, "Church Broadcast Master unloaded");
}
