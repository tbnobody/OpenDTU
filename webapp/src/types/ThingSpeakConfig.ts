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

export interface ThingSpeakChannelStatus {
    enabled: boolean;
    last_upload: number; // seconds since last successful upload, -1 = never
    last_entry_id: number;
}

export interface ThingSpeakStatus {
    enabled: boolean;
    network_connected: boolean;
    upload_running: boolean;
    waiting_for_data: boolean;
    queue_count: number;
    queue_size: number;
    success_count: number;
    error_count: number;
    dropped_count: number;
    last_error: number; // ThingSpeakError in include/ThingSpeak.h
    last_http_code: number;
    channels: Array<ThingSpeakChannelStatus>;
}

export interface ThingSpeakConfig {
    enabled: boolean;
    url: string;
    interval: number;
    min_interval: number;
    channels: Array<ThingSpeakChannel>;
}
