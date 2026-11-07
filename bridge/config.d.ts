export interface KukuTopics {
  base: string;
  all: string;
  command: string;
  status: string;
  event: string;
  telemetry: string;
  health: string;
}

export const MQTT_HOST: string;
export const MQTT_PORT: number;
export const MQTT_URL: string;
export const MQTT_USER: string | undefined;
export const MQTT_PASSWORD: string | undefined;
export const MQTT_BIND: string;
export const MQTT_CLOUD_URL: string;
export const MQTT_CLOUD_USER: string | undefined;
export const MQTT_CLOUD_PASSWORD: string | undefined;
export const DEVICE_ID: string;
export const TOPIC_PREFIX: string;
export const CMD_VERSION: number;
export const CMD_MAX_BYTES: number;
export const VALID_EMOTIONS: readonly string[];
export const EMOTION_ALIASES: Readonly<Record<string, string>>;
export const ROBOT_ACTIONS: readonly string[];
export function topics(deviceId?: string): KukuTopics;
export function makeClientId(role?: string): string;

