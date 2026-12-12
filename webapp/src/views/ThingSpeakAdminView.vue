<template>
    <BasePage :title="$t('thingspeakadmin.ThingSpeakSettings')" :isLoading="dataLoading">
        <BootstrapAlert
            v-model="alert.show"
            dismissible
            :variant="alert.type"
            :auto-dismiss="alert.type != 'success' ? 0 : 5000"
        >
            {{ alert.message }}
        </BootstrapAlert>

        <CardElement
            v-if="status && status.enabled"
            :text="$t('thingspeakadmin.Status')"
            textVariant="text-bg-secondary"
            class="mb-3"
        >
            <div class="table-responsive">
                <table class="table table-sm mb-0">
                    <tbody>
                        <tr>
                            <th>{{ $t('thingspeakadmin.State') }}</th>
                            <td>
                                <span v-if="!status.network_connected" class="badge text-bg-danger">
                                    {{ $t('thingspeakadmin.StateNoNetwork') }}
                                </span>
                                <span v-else-if="status.upload_running" class="badge text-bg-info">
                                    {{ $t('thingspeakadmin.StateUploading') }}
                                </span>
                                <span v-else-if="status.waiting_for_data" class="badge text-bg-secondary">
                                    {{ $t('thingspeakadmin.StateWaitingForData') }}
                                </span>
                                <span v-else class="badge text-bg-success">
                                    {{ $t('thingspeakadmin.StateActive') }}
                                </span>
                            </td>
                        </tr>
                        <tr>
                            <th>{{ $t('thingspeakadmin.Buffer') }}</th>
                            <td>{{ status.queue_count }} / {{ status.queue_size }}</td>
                        </tr>
                        <tr>
                            <th>{{ $t('thingspeakadmin.Counters') }}</th>
                            <td>
                                {{
                                    $t('thingspeakadmin.CountersValue', {
                                        success: status.success_count,
                                        error: status.error_count,
                                        dropped: status.dropped_count,
                                    })
                                }}
                            </td>
                        </tr>
                        <tr v-if="status.last_error != 0">
                            <th>{{ $t('thingspeakadmin.LastError') }}</th>
                            <td>
                                {{ $t('thingspeakadmin.errors.' + status.last_error) }}
                                <span v-if="status.last_http_code > 0">(HTTP {{ status.last_http_code }})</span>
                            </td>
                        </tr>
                        <template v-for="(channel, c) in status.channels" :key="c">
                            <tr v-if="channel.enabled">
                                <th>{{ $t('thingspeakadmin.Channel', { num: c + 1 }) }}</th>
                                <td>
                                    <template v-if="channel.last_upload < 0">
                                        {{ $t('thingspeakadmin.NeverUploaded') }}
                                    </template>
                                    <template v-else>
                                        {{
                                            $t('thingspeakadmin.LastUpload', {
                                                sec: channel.last_upload,
                                                id: channel.last_entry_id,
                                            })
                                        }}
                                    </template>
                                </td>
                            </tr>
                        </template>
                    </tbody>
                </table>
            </div>
        </CardElement>

        <form @submit="saveThingSpeakConfig">
            <CardElement :text="$t('thingspeakadmin.ThingSpeakConfiguration')" textVariant="text-bg-primary">
                <InputElement
                    :label="$t('thingspeakadmin.EnableThingSpeak')"
                    v-model="config.enabled"
                    type="checkbox"
                    wide
                />

                <template v-if="config.enabled">
                    <InputElement
                        :label="$t('thingspeakadmin.Url')"
                        v-model="config.url"
                        type="text"
                        maxlength="128"
                        :tooltip="$t('thingspeakadmin.UrlHint')"
                        wide
                    />

                    <InputElement
                        :label="$t('thingspeakadmin.Interval')"
                        v-model="config.interval"
                        type="number"
                        :min="String(config.min_interval)"
                        max="86400"
                        :postfix="$t('thingspeakadmin.Seconds')"
                        :tooltip="$t('thingspeakadmin.IntervalHint', { min: config.min_interval })"
                        wide
                    />
                </template>
            </CardElement>

            <template v-if="config.enabled">
                <CardElement
                    v-for="(channel, c) in config.channels"
                    :key="c"
                    :text="$t('thingspeakadmin.Channel', { num: c + 1 })"
                    textVariant="text-bg-primary"
                    add-space
                >
                    <InputElement
                        :label="$t('thingspeakadmin.EnableChannel')"
                        :placeholder="'channel' + c"
                        v-model="channel.enabled"
                        type="checkbox"
                        wide
                    />

                    <template v-if="channel.enabled">
                        <InputElement
                            :label="$t('thingspeakadmin.WriteApiKey')"
                            :placeholder="'WRITEAPIKEY' + c"
                            v-model="channel.write_api_key"
                            type="password"
                            maxlength="16"
                            :tooltip="$t('thingspeakadmin.WriteApiKeyHint')"
                            wide
                        />

                        <div class="table-responsive">
                            <table class="table table-sm align-middle">
                                <thead>
                                    <tr>
                                        <th>{{ $t('thingspeakadmin.Field') }}</th>
                                        <th>{{ $t('thingspeakadmin.Inverter') }}</th>
                                        <th>{{ $t('thingspeakadmin.Source') }}</th>
                                        <th>{{ $t('thingspeakadmin.Value') }}</th>
                                    </tr>
                                </thead>
                                <tbody>
                                    <tr v-for="(field, f) in channel.fields" :key="f">
                                        <td>field{{ f + 1 }}</td>
                                        <td>
                                            <select
                                                class="form-select form-select-sm"
                                                :value="field.serial"
                                                @change="onInverterChange(field, $event)"
                                            >
                                                <option value="">{{ $t('thingspeakadmin.Unused') }}</option>
                                                <option v-for="inv in inverters" :key="inv.serial" :value="inv.serial">
                                                    {{ inv.name }} ({{ inv.serial }})
                                                </option>
                                            </select>
                                        </td>
                                        <td>
                                            <select
                                                class="form-select form-select-sm"
                                                :disabled="field.serial == ''"
                                                :value="field.type + ':' + field.channel"
                                                @change="onSourceChange(field, $event)"
                                            >
                                                <option
                                                    v-for="src in sourceOptions(field.serial)"
                                                    :key="src.key"
                                                    :value="src.key"
                                                >
                                                    {{ src.label }}
                                                </option>
                                            </select>
                                        </td>
                                        <td>
                                            <select
                                                class="form-select form-select-sm"
                                                :disabled="field.serial == ''"
                                                v-model="field.field"
                                            >
                                                <option
                                                    v-for="fld in fieldOptions[field.type]"
                                                    :key="fld.id"
                                                    :value="fld.id"
                                                >
                                                    {{ $t('thingspeakadmin.fields.' + fld.name) }}
                                                </option>
                                            </select>
                                        </td>
                                    </tr>
                                </tbody>
                            </table>
                        </div>

                        <button
                            type="button"
                            class="btn btn-outline-secondary btn-sm"
                            :disabled="inverters.length == 0"
                            @click="applySuggestion(channel)"
                        >
                            {{ $t('thingspeakadmin.ApplySuggestion') }}
                        </button>
                        <BIconInfoCircle class="ms-2" v-tooltip :title="$t('thingspeakadmin.ApplySuggestionHint')" />
                    </template>
                </CardElement>
            </template>

            <FormFooter @reload="getThingSpeakConfig" />
        </form>
    </BasePage>
</template>

<script lang="ts">
import BasePage from '@/components/BasePage.vue';
import BootstrapAlert from '@/components/BootstrapAlert.vue';
import CardElement from '@/components/CardElement.vue';
import FormFooter from '@/components/FormFooter.vue';
import InputElement from '@/components/InputElement.vue';
import type { AlertResponse } from '@/types/AlertResponse';
import type { Inverter } from '@/types/InverterConfig';
import type { ThingSpeakChannel, ThingSpeakConfig, ThingSpeakField, ThingSpeakStatus } from '@/types/ThingSpeakConfig';
import { authHeader, handleResponse } from '@/utils/authentication';
import { BIconInfoCircle } from 'bootstrap-icons-vue';
import { defineComponent } from 'vue';

// Must match ChannelType_t and FieldId_t in lib/Hoymiles/src/parser/StatisticsParser.h
const TYPE_AC = 0;
const TYPE_DC = 1;
const TYPE_INV = 2;

const FLD_UDC = 0;
const FLD_IDC = 1;
const FLD_PDC = 2;
const FLD_YD = 3;
const FLD_YT = 4;
const FLD_UAC = 5;
const FLD_IAC = 6;
const FLD_PAC = 7;
const FLD_F = 9;
const FLD_T = 10;
const FLD_PF = 12;
const FLD_EFF = 13;
const FLD_IRR = 14;

interface FieldOption {
    id: number;
    name: string;
}

interface SourceOption {
    key: string;
    label: string;
}

export default defineComponent({
    components: {
        BasePage,
        BootstrapAlert,
        CardElement,
        FormFooter,
        InputElement,
        BIconInfoCircle,
    },
    data() {
        return {
            dataLoading: true,
            config: {} as ThingSpeakConfig,
            status: null as ThingSpeakStatus | null,
            statusInterval: 0,
            inverters: [] as Array<Inverter>,
            alert: {} as AlertResponse,
            // Allowed values per channel type, must match isAllowedField() in src/WebApi_thingspeak.cpp
            fieldOptions: {
                [TYPE_AC]: [
                    { id: FLD_PAC, name: 'PowerAc' },
                    { id: FLD_UAC, name: 'VoltageAc' },
                    { id: FLD_IAC, name: 'CurrentAc' },
                    { id: FLD_F, name: 'Frequency' },
                    { id: FLD_PF, name: 'PowerFactor' },
                ],
                [TYPE_DC]: [
                    { id: FLD_PDC, name: 'PowerDc' },
                    { id: FLD_UDC, name: 'VoltageDc' },
                    { id: FLD_IDC, name: 'CurrentDc' },
                    { id: FLD_YD, name: 'YieldDay' },
                    { id: FLD_YT, name: 'YieldTotal' },
                    { id: FLD_IRR, name: 'Irradiation' },
                ],
                [TYPE_INV]: [
                    { id: FLD_YD, name: 'YieldDay' },
                    { id: FLD_YT, name: 'YieldTotal' },
                    { id: FLD_PDC, name: 'PowerDcTotal' },
                    { id: FLD_T, name: 'Temperature' },
                    { id: FLD_EFF, name: 'Efficiency' },
                ],
            } as Record<number, Array<FieldOption>>,
        };
    },
    created() {
        this.getInverterList();
        this.getThingSpeakConfig();
        this.getThingSpeakStatus();
        this.statusInterval = setInterval(this.getThingSpeakStatus, 10000);
    },
    unmounted() {
        clearInterval(this.statusInterval);
    },
    methods: {
        getThingSpeakStatus() {
            fetch('/api/thingspeak/status', { headers: authHeader() })
                .then((response) => handleResponse(response, this.$emitter, this.$router))
                .then((data) => {
                    this.status = data;
                });
        },
        getInverterList() {
            fetch('/api/inverter/list', { headers: authHeader() })
                .then((response) => handleResponse(response, this.$emitter, this.$router))
                .then((data) => {
                    this.inverters = data.inverter;
                });
        },
        getThingSpeakConfig() {
            this.dataLoading = true;
            fetch('/api/thingspeak/config', { headers: authHeader() })
                .then((response) => handleResponse(response, this.$emitter, this.$router))
                .then((data) => {
                    this.config = data;
                    this.dataLoading = false;
                });
        },
        saveThingSpeakConfig(e: Event) {
            e.preventDefault();

            const formData = new FormData();
            formData.append('data', JSON.stringify(this.config));

            fetch('/api/thingspeak/config', {
                method: 'POST',
                headers: authHeader(),
                body: formData,
            })
                .then((response) => handleResponse(response, this.$emitter, this.$router))
                .then((response) => {
                    this.alert.message = this.$t('apiresponse.' + response.code, response.param);
                    this.alert.type = response.type;
                    this.alert.show = true;
                });
        },
        sourceOptions(serial: string): Array<SourceOption> {
            const options: Array<SourceOption> = [
                { key: TYPE_INV + ':0', label: this.$t('thingspeakadmin.SourceInverter') },
                { key: TYPE_AC + ':0', label: this.$t('thingspeakadmin.SourceAc') },
            ];
            const inv = this.inverters.find((i) => i.serial == serial);
            inv?.channel.forEach((chan, idx) => {
                const name = chan.name ? ' (' + chan.name + ')' : '';
                options.push({
                    key: TYPE_DC + ':' + idx,
                    label: this.$t('thingspeakadmin.SourceDc', { num: idx + 1 }) + name,
                });
            });
            return options;
        },
        setField(field: ThingSpeakField, type: number, channel: number, fieldId: number) {
            field.type = type;
            field.channel = channel;
            field.field = fieldId;
        },
        onInverterChange(field: ThingSpeakField, event: Event) {
            field.serial = (event.target as HTMLSelectElement).value;
            // Start with a sensible default for newly assigned fields
            this.setField(field, TYPE_INV, 0, FLD_YD);
        },
        onSourceChange(field: ThingSpeakField, event: Event) {
            const [type, channel] = (event.target as HTMLSelectElement).value.split(':').map(Number);
            const allowed = this.fieldOptions[type!]!;
            const fieldId = allowed.some((o) => o.id == field.field) ? field.field : allowed[0]!.id;
            this.setField(field, type!, channel!, fieldId);
        },
        applySuggestion(channel: ThingSpeakChannel) {
            // Per-module comparison: DC power and DC yield of each input,
            // filled up with inverter totals if there are fewer than 4 inputs.
            const inv = this.inverters[0]!;
            const count = inv.channel.length;
            const mapping: Array<[number, number, number]> = [];
            for (let i = 0; i < count; i++) mapping.push([TYPE_DC, i, FLD_PDC]);
            for (let i = 0; i < count; i++) mapping.push([TYPE_DC, i, FLD_YD]);
            mapping.push([TYPE_INV, 0, FLD_YD], [TYPE_INV, 0, FLD_YT], [TYPE_AC, 0, FLD_PAC], [TYPE_INV, 0, FLD_T]);

            channel.fields.forEach((field, f) => {
                const entry = mapping[f];
                if (entry === undefined) {
                    field.serial = '';
                    this.setField(field, TYPE_INV, 0, FLD_YD);
                    return;
                }
                field.serial = inv.serial;
                this.setField(field, entry[0], entry[1], entry[2]);
            });
        },
    },
});
</script>
