export interface ThingSpeakField {
    serial: string; // empty = field not used
    type: number; // ChannelType_t: 0 = AC, 1 = DC, 2 = INV
    channel: number; // ChannelNum_t
    field: number; // FieldId_t
}

export interface ThingSpeakChannel {
    enabled: boolean;
    write_api_key: string;
    fields: Array<ThingSpeakField>;
}

export interface ThingSpeakConfig {
    enabled: boolean;
    url: string;
    interval: number;
    min_interval: number;
    channels: Array<ThingSpeakChannel>;
}
