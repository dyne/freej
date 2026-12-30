export const pointerActions = ['pointerdown', 'pointermove', 'pointerup', 'pointercancel', 'click']
export const pointerTypes = ['', 'mouse', 'pen', 'touch']
export const maxPointerEvents = 256

const eventFields = ['type', 'x', 'y', 'pointerId', 'pointerType', 'button', 'buttons']
const invalidInput = () => new TypeError('Expected bounded HD pointer events with canvas coordinates.')

function dataValue(record, key) {
  const field = Object.getOwnPropertyDescriptor(record, key)
  if (!field) return undefined
  if (!Object.hasOwn(field, 'value')) throw invalidInput()
  return field.value
}

export function hdPointerEvents(events) {
  if (!Array.isArray(events)) throw invalidInput()
  const count = dataValue(events, 'length')
  if (!Number.isInteger(count) || count < 0 || count > maxPointerEvents) throw invalidInput()
  const batch = []
  for (let i = 0; i < count; ++i) {
    const event = dataValue(events, i)
    if (event === null || typeof event !== 'object' || Array.isArray(event)) throw invalidInput()
    // Serialize only the documented scalar fields. Neither accessors, custom
    // serialization hooks nor unrelated payloads can inflate the mailbox.
    const record = Object.create(null)
    for (const field of eventFields) record[field] = dataValue(event, field)
    const { type, x, y, pointerId, pointerType, button, buttons } = record
    if (!pointerActions.includes(type) || !Number.isFinite(x) || !Number.isFinite(y) ||
        (pointerId !== undefined && !Number.isInteger(pointerId)) ||
        (pointerType !== undefined && !pointerTypes.includes(pointerType)) ||
        (button !== undefined && !Number.isInteger(button)) ||
        (buttons !== undefined && (!Number.isInteger(buttons) || buttons < 0)))
      throw invalidInput()
    batch.push(record)
  }
  return batch
}
