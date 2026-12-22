import type { ButtonHTMLAttributes } from "react";

const paths = {
    layers: "M2 7 12 2 22 7 12 12Z M2 12 12 17 22 12 M2 17 12 22 22 17",
    sat: "M8 11 13 6 18 11 13 16Z M15 7 19 3 22 6 18 10 M6 14 2 18 5 21 9 17 M7 9Q5 14 11 17 M7 17 4 20 M10 5 14 1 23 10 19 14",
    dish: "M4 5Q0 20 18 19L4 5ZM11 12 17 6M9 18 5 22H16L13 19M16 3A5 5 0 0 1 21 8M16 0A8 8 0 0 1 24 8",
    wave: "M1 13H6L9 5 13 20 16 9 18 13H23",
    settings:
        "M10 2H14L15 5 17 6 20 5 22 9 20 11V13L22 15 20 19 17 18 15 19 14 22H10L9 19 7 18 4 19 2 15 4 13V11L2 9 4 5 7 6 9 5Z M15.5 12A3.5 3.5 0 1 1 8.5 12A3.5 3.5 0 1 1 15.5 12",
    tasks: "M8 5H21M8 12H21M8 19H21M2 4H4V6H2ZM2 11H4V13H2ZM2 18H4V20H2Z",
    fault: "M12 2 23 21H1ZM12 9V14M12 17V18",
    setup: "M3 6H7M11 6H21M3 12H14M18 12H21M3 18H5M9 18H21 M7 4H11V8H7ZM14 10H18V14H14ZM5 16H9V20H5Z",
    home: "M2 11 12 2 22 11M5 9V21H10V14H14V21H19V9",
    focus: "M3 9V3H9M15 3H21V9M21 15V21H15M9 21H3V15 M16 12A4 4 0 1 1 8 12A4 4 0 1 1 16 12",
    full: "M3 9V3H9M15 3H21V9M21 15V21H15M9 21H3V15",
    exit: "M9 3V9H3M15 3V9H21M21 15H15V21M9 21V15H3",
    play: "M6 3 20 12 6 21Z",
    pause: "M6 4H9V20H6Z M15 4H18V20H15Z",
    step: "M5 5 15 12 5 19Z M19 5V19",
    next: "M3 6 11 12 3 18Z M12 6 20 12 12 18Z",
    reset: "M4 10A8 8 0 1 1 5 17 M4 4V10H10",
    close: "M5 5 19 19M5 19 19 5",
    arrow: "M7 10 12 15 17 10",
    search: "M16 10A6 6 0 1 1 4 10A6 6 0 1 1 16 10M14.5 14.5 21 21",
    check: "M4 12 10 18 21 6",
    expand: "M8 4 16 12 8 20",
};
export type IconName = keyof typeof paths;
export function Icon({ name, size = 20 }: { name: IconName; size?: number }) {
    return (
        <svg
            aria-hidden="true"
            viewBox="0 0 24 24"
            width={size}
            height={size}
            fill={name === "play" || name === "pause" ? "currentColor" : "none"}
            stroke="currentColor"
            strokeWidth="1.55"
            strokeLinejoin="round"
            strokeLinecap="round"
        >
            <path d={paths[name]} />
        </svg>
    );
}
export function Tool({
    icon,
    label,
    size,
    ...props
}: ButtonHTMLAttributes<HTMLButtonElement> & { icon: IconName; label: string; size?: number }) {
    return (
        <button className="tool" title={label} aria-label={label} {...props}>
            <Icon name={icon} size={size} />
        </button>
    );
}
export function Mark() {
    return (
        <div className="mark" aria-label="ORBIT">
            <svg
                viewBox="0 0 28 28"
                width="27"
                height="27"
                fill="none"
                strokeWidth="1.65"
                aria-hidden="true"
            >
                <path d="M26 16a12.1 12.1 0 1 1-13-14" stroke="currentColor" />
                <path d="M13 2q10 0 13 10" stroke="#72d5f5" />
                <circle cx="26" cy="12" r="1.6" fill="#72d5f5" />
            </svg>
            RBIT
        </div>
    );
}
