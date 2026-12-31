// Wire data and generated facts for pages and Node clients.
export {
  COMMAND_HANDLER_FAILED, COMMAND_QUEUE_FULL, COMMAND_SHUTDOWN, EVENTS_OTHER_SESSION, INSTRUMENT_NOT_FOUND,
  PIECE_UI_TYPE_ERROR, PROGRAM_UI_ERROR, PROGRAM_UI_OVER_MEMORY,
} from '../codes.gen.js';
export type { CommandEvent, Commands } from '../commands.gen.js';
export { PRODUCTS } from '../names.gen.js';
export { decode, encode } from '../protocol/codec.js';
export { CLOSE, kindName, LIMITS, STREAM_PATH, TOKEN_PARAM } from '../protocol/messages.js';
export { HTTP_API_PREFIX } from '../versions.gen.js';
