export let count = 0;
export function up() { count++; }
export default (w) => "def " + w + " " + helper();
function helper() { return "h"; }
const o = 7; export { o as "odd name", late };
function late() { return count * 10; }
